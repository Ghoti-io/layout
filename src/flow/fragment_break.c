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
 * Breaking a box across fragmentainers (break_internal.h; design.md section 16): what every mode shares, and a block box's
 * part: which child a break comes before, how much of the box a fragment holds, and the token it goes on from.
 *
 * A child asks for the break before it by not beginning (a token with `before`). The box puts it where one is possible: before
 * the child where a sibling precedes it, else before itself, and so on up. A box that has nothing before it to break after
 * takes the break inside itself, after its start edges, and in a fragmentainer that holds nothing yet the child stays.
 */

#include "../core/box_internal.h"
#include "../core/box_table.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>

#include "block_internal.h"
#include "break_internal.h"
#include "exclusion.h"
#include "float_internal.h"
#include "math_internal.h"
#include "region.h"

#include <stdint.h>
#include <string.h>

enum { SIZE = 0, LEAST = 1, MOST = 2 };

GLAY_Result glay__monolith_resume(GLAY_ModeStep * step, GLAY_Error * error) {
  (void)step;
  return glay__block_fail(error, GLAY_ERR_INTERNAL, "A box that does not break was resumed after a break", NULL);
}

GLAY_Unit glay__least_progress(const GLAY_Environment * env) {
  return glay__device(glay_unit_from_raw(GLAY_UNIT_PER_PX, NULL), glay__device_pixel_ratio(env));
}

GLAY_Result glay__fragmentainer_enter(GLAY_ConstraintSpace * space, GLAY_FragmentationKind kind, GLAY_Unit block_size,
    uint8_t enclosing, uint64_t index, const GLAY_BreakToken * from, const GLAY_Limits * limits, GLAY_Error * error) {
  if (index >= limits->max_fragmentainers) {
    glay__error_set(error, GLAY_ERR_LIMIT, "A flow is broken into more fragmentainers than the limit", "max_fragmentainers");
    return GLAY_ERR_LIMIT;
  }
  memset(&space->fragmentainer, 0, sizeof space->fragmentainer);
  space->fragmentainer.kind = kind;
  space->fragmentainer.block_size = glay_unit_max_of(block_size, glay__least_progress(space->environment));
  space->fragmentainer.enclosing = enclosing;
  space->fragmentainer.later = index > 0 || from; /* (columns in columns are counted anew in each of those) */
  space->after_break = from != NULL;
  space->fragmentainer_start = !from ? GLAY_FRAGMENTAINER_FIRST
      : glay_break_token_cause(from) != GLAY_BREAK_CAUSE_ROOM ? GLAY_FRAGMENTAINER_AFTER_FORCED : GLAY_FRAGMENTAINER_AFTER_UNFORCED;
  memset(&space->fragmentainer_held, 0, sizeof space->fragmentainer_held);
  space->exclusions = NULL;
  space->bfc_settled = true;
  space->bfc_offset.block_offset = glay_unit_zero();
  memset(&space->margin_strut, 0, sizeof space->margin_strut);
  memset(&space->float_state, 0, sizeof space->float_state);
  return GLAY_OK;
}

/* ---- forced breaks (CSS Fragmentation 4, "Forced Breaks") ---- */

GLAY_BreakWish glay__break_wish(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool after) {
  static const struct {
    const char * word;
    GLAY_BreakWish wish;
  } words[] = {
      {"avoid", {0, 0xe, 0}},
      {"avoid-page", {0, GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), 0}},
      {"avoid-column", {0, GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN), 0}},
      {"avoid-region", {0, GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION), 0}},
      {"always", {GLAY_BREAK_NEAREST, 0, 0}},
      {"all", {0xe, 0, 0}},
      {"page", {GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), 0, 0}},
      {"left", {GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), 0, GLAY_BREAK_SIDE_LEFT}},
      {"right", {GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), 0, GLAY_BREAK_SIDE_RIGHT}},
      {"recto", {GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), 0, GLAY_BREAK_SIDE_RECTO}},
      {"verso", {GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), 0, GLAY_BREAK_SIDE_VERSO}},
      {"column", {GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN), 0, 0}},
      {"region", {GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION), 0, 0}},
  };
  GLAY_BreakWish none = {0, 0, 0};
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, after ? props->break_after : props->break_before) : NULL;
  for (size_t i = 0; v && i < sizeof words / sizeof *words; i++) {
    if (glay__is_keyword(v, words[i].word)) {
      return words[i].wish;
    }
  }
  return none;
}

uint8_t glay__break_inside(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->break_inside) : NULL;
  return !v ? 0
      : glay__is_keyword(v, "avoid") ? 0xe
      : glay__is_keyword(v, "avoid-page") ? GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE)
      : glay__is_keyword(v, "avoid-column") ? GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN)
      : glay__is_keyword(v, "avoid-region") ? GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION) : 0;
}

void glay__fragmentainer_endless(GLAY_ConstraintSpace * space) {
  space->fragmentainer.endless = true;
  space->fragmentainer.block_size = glay_unit_from_raw(GLAY_UNIT_MAX_RAW / 2, NULL); /* (sums with it are exact) */
}

GLAY_BreakPoint * glay__fragmentainer_better(const GLAY_LayoutResult * res) {
  return glay_fragment_break_token(glay_layout_result_fragment(res)) ? glay_layout_result_outputs(res)->best_break : NULL;
}

/* How a box stands to a break inside it. */
typedef enum Kind {
  BREAKS, /* a block container of block-level boxes, which goes on after it */
  WHOLE   /* monolithic: CSS Fragmentation 3, 4.1, and what it lets a UA treat so */
} Kind;

/* Whether a box is a scroll container. A table never is, but `hidden` applies to one, and both browsers keep that table whole; what
   would scroll it does not (CSS Tables 3). */
static bool cuts_or_scrolls(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style) {
  if (glay__table_wrapper(box)) {
    return glay__is_keyword(gmark_css_computed_root(style, props->overflow_x), "hidden") &&
        glay__is_keyword(gmark_css_computed_root(style, props->overflow_y), "hidden");
  }
  return glay__overflow_scrolls(props, style);
}

bool glay__break_never(const GLAY_FlowProps * props, const GMARK_CSS_Flow * in, const GLAY_Fragmentainer * f, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * style = glay_box_anonymous(box) ? NULL : glay__block_style_of(box);
  GLAY_Containment contain;
  if (glay__box_replaced(box) || glay__box_html(box)->control || glay__box_legend(box) || glay__frameset_whole(glay_box_mode(box)) ||
      (style && !glay__fragmentainer_paged(f) && cuts_or_scrolls(props, box, style))) {
    return true; /* (a rendered legend is in its fieldset's border; a frameset is monolithic, as in Chromium) */
  }
  if (style) {
    /* The root element's box, the child of the box round its fragment boxes, has the principal writing mode, which may be its body's
       (CSS Writing Modes 4, 8): it is of no other flow than the one around it. */
    const GLAY_Box * around = glay_box_parent(box);
    const bool root = around && glay_box_anonymous(around) && !glay_box_parent(around);
    const GMARK_CSS_Flow flow = root ? *in : gmark_css_computed_flow(style);
    glay__containment_read(props, style, &contain);
    /* (Size containment "has no effect" on an internal table box: CSS Containment 2, 3.1.) */
    return (contain.size && glay__box_table(box)->part != GLAY_TABLE_BOX_CELL) || glay__box_skip(box)->skipping ||
        gmark_css_flow_axis(&flow, true) != gmark_css_flow_axis(in, true) || flow.writing_mode != in->writing_mode;
  }
  return false;
}

/* Whether `box` is a formula that is broken into lines, between which it is divided. What it holds is in no block-and-inline flow, so a
   break value there asks for nothing. (An `mtd` is broken into lines too, but is always in a formula, whose tables are whole.) */
static bool formula(const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  const GLAY_BlockModeData * data = mode && mode->step == glay__block_step ? (const GLAY_BlockModeData *)mode->ctx : NULL;
  return data && data->math && glay__math_breaks(data->inl, box);
}

static Kind kind_in(const GLAY_FlowProps * props, const GMARK_CSS_Flow * in, const GLAY_Fragmentainer * f, const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  const GLAY_BlockModeData * data;
  if (glay__region_content(box)) {
    return BREAKS;
  }
  if (glay__box_table(box)->part == GLAY_TABLE_BOX_GRID) {
    return BREAKS; /* (where its wrapper does, which has the same style) */
  }
  if (glay__break_never(props, in, f, box)) {
    return WHOLE;
  }
  if (!mode || (mode->step != glay__block_step && !glay__table_wrapper(box))) {
    return WHOLE; /* a row or a row group, which the table's own mode divides: no block flow asks of one */
  }
  data = (const GLAY_BlockModeData *)mode->ctx;
  if (data->math) {
    return formula(box) ? BREAKS : WHOLE;
  }
  return BREAKS;
}

static Kind kind_of(const BlockLocal * l, const GLAY_Box * box) {
  return kind_in(l->data->props, &l->flow, &l->brk.within, box);
}

static bool breaks(const BlockLocal * l, const GLAY_Box * box) {
  return kind_of(l, box) == BREAKS;
}

/* What the mode of `box` has, if it is that of a block container or of what is laid out like one. */
static const GLAY_BlockModeData * block_data(const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  return mode && mode->step == glay__block_step ? (const GLAY_BlockModeData *)mode->ctx : NULL;
}

bool glay__block_break_grid(const GLAY_Box * box) {
  const GLAY_BlockModeData * data = block_data(box);
  return data && data->grid;
}

/* Whether what is in `box` is lines, so that none of its children is at block level. */
static bool holds_lines(const GLAY_Box * box) {
  const GLAY_BlockModeData * data = block_data(box);
  return data && data->inl && glay__inline_owner(data->inl, box);
}

/* The first or last block-level box in flow in `box`, or NULL. What is left of an inline box before or after a block in it is none
   (glay__inline_without_lines()). */
static const GLAY_Box * end_child(const GLAY_Box * box, bool last) {
  const GLAY_BlockModeData * data = block_data(box);
  const GLAY_InlineEnv * inl = data ? data->inl : NULL;
  const GLAY_Box * found = NULL;
  for (const GLAY_Box * k = holds_lines(box) ? NULL : glay__block_in_flow(glay_box_first_child(box)); k && (last || !found);
       k = glay__block_in_flow(glay_box_next_sibling(k))) {
    found = inl && glay__inline_without_lines(inl, k) ? found : k;
  }
  return found;
}

/* The first or last child of `box`, a part of a table, by the order of display: a header comes before the other row groups, and
   a footer after them. Of a wrapper that is its first caption at that side, or its grid. Of a grid or a row group it is one
   that has a row. */
static const GLAY_Box * end_part(const GLAY_FlowProps * props, const GLAY_Box * box, bool last) {
  const GLAY_TableBoxPart part = (GLAY_TableBoxPart)glay__box_table(box)->part;
  const GLAY_Box * found = NULL;
  if (part == GLAY_TABLE_BOX_WRAPPER) {
    const GLAY_Box * grid = glay_box_first_child(box);
    for (const GLAY_Box * k = grid ? glay_box_next_sibling(grid) : NULL; k && (last || !found); k = glay_box_next_sibling(k)) {
      found = glay__table_caption_below(props, k) == last ? k : found;
    }
    return found ? found : grid;
  }
  for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
    const uint8_t is = glay__box_table(k)->part;
    if (part == GLAY_TABLE_BOX_ROW) {
      return k; /* (and the others after it: glay__break_wish_at()) */
    }
    if (is != GLAY_TABLE_BOX_ROW && (is < GLAY_TABLE_BOX_ROW_GROUP || is > GLAY_TABLE_BOX_FOOTER_GROUP || !glay_box_first_child(k))) {
      continue;
    }
    if (is == (last ? GLAY_TABLE_BOX_FOOTER_GROUP : GLAY_TABLE_BOX_HEADER_GROUP)) {
      return k;
    }
    if (!found || (last ? is != GLAY_TABLE_BOX_HEADER_GROUP : glay__box_table(found)->part == GLAY_TABLE_BOX_FOOTER_GROUP)) {
      found = k;
    }
  }
  return found;
}

/* Leave out of `w` what asks for a break between columns, or for none. */
static void no_column(GLAY_BreakWish * w) {
  w->force &= (uint8_t)~(GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN) | GLAY_BREAK_NEAREST);
  w->avoid &= (uint8_t)~GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN);
}

/* What `w` asks for of columns it asks for of those around. */
static void column_around(GLAY_BreakWish * w) {
  const uint8_t own = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN);
  w->force |= w->force & (own | GLAY_BREAK_NEAREST) ? GLAY_BREAK_COLUMN_AROUND : 0;
  w->avoid |= w->avoid & own ? GLAY_BREAK_COLUMN_AROUND : 0;
}

GLAY_BreakWish glay__break_wish_at(const GLAY_FlowProps * props, const GMARK_CSS_Flow * in, const GLAY_Fragmentainer * f, const GLAY_Box * box, bool after) {
  GLAY_BreakWish all = {0, 0, 0};
  /* How many multi-column containers are around `b` in `box`: a break between columns is one of the innermost's. What spans its columns is in
     none, and where `box` does, or is in such a box, it is a break between those around. */
  int level = 0;
  for (const GLAY_Box * b = box; b;) {
    const uint8_t part = glay__box_table(b)->part;
    /* (What a table's element asks for of a break before or after it is its wrapper's alone: its grid is beside the captions,
       and no break of the element's is between them.) */
    GLAY_BreakWish w = glay__break_wish(props, part == GLAY_TABLE_BOX_GRID || (glay_box_anonymous(b) && !glay__table_wrapper(b)) ? NULL
        : glay__block_style_of(b), after);
    const GLAY_Box * next = NULL;
    const GLAY_Box * around;
    level -= glay__multicol_spans(props, b);
    if (level < 0) {
      column_around(&w);
    }
    if (level) {
      no_column(&w);
    }
    level += glay__multicol_flow(b) != NULL;
    all.force |= w.force;
    all.avoid |= w.avoid;
    if (w.side && (!after || !all.side)) {
      all.side = w.side;
    }
    GLAY_Containment contain;
    glay__containment_read(props, glay_box_anonymous(b) ? NULL : glay__block_style_of(b), &contain);
    if (contain.layout) {
      /* Forced breaks in it "do not propagate to the parent" (CSS Containment 2, 3.3). One at its edge has no effect: the text's note
         has a break between a box and its container there, and neither browser makes one. */
    }
    else if (part >= GLAY_TABLE_BOX_GRID && part <= GLAY_TABLE_BOX_ROW) {
      next = end_part(props, b, after);
    }
    else if (!formula(b) && kind_in(props, in, f, b) == BREAKS) {
      next = part == GLAY_TABLE_BOX_WRAPPER ? end_part(props, b, after) : glay__block_break_grid(b) ? NULL /* (its rows are known once it is laid out) */
          : glay__box_flex_container(b) ? glay__flex_end_box(props, b, after, NULL)
                                                                       : end_child(b, after);
    }
    /* Each cell of a row is at both ends of it, and so is each item of a flex container's one line. */
    while (!next && b != box) {
      around = glay_box_parent(b);
      if (glay__box_table(b)->part == GLAY_TABLE_BOX_CELL) {
        next = glay_box_next_sibling(b);
      }
      else if (glay__box_flex_container(around) && !glay__block_break_grid(around)) {
        next = glay__flex_end_box(props, around, after, b);
      }
      level += (int)glay__multicol_spans(props, b) - (glay__multicol_flow(b) != NULL);
      b = around;
    }
    b = next;
  }
  return all;
}

/* What `page` of `box` names, or NULL for `auto`. */
static const GMARK_CSS_Value * page_of(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * style = glay_box_anonymous(box) && !glay__table_wrapper(box) ? NULL : glay__block_style_of(box);
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->page) : NULL;
  return v && !glay__is_keyword(v, "auto") ? v : NULL;
}

/* The page name of `box` at one end, as far as it is named in `box` itself: what the innermost box at that end has, or the nearest
   round it up to `box` that is not `auto`. (`page` applies to the boxes at class A break points, so not to items or cells; what may
   not be divided hands out its children's names all the same: CSS Paged Media 3, 7.1 excepts nothing.) */
static const GMARK_CSS_Value * page_at(const GLAY_FlowProps * props, const GLAY_Box * box, bool after) {
  const GMARK_CSS_Value * named = NULL;
  while (box) {
    const uint8_t part = glay__box_table(box)->part;
    const GLAY_BlockModeData * data = block_data(box);
    const GMARK_CSS_Value * own = page_of(props, box);
    named = own ? own : named;
    box = part == GLAY_TABLE_BOX_WRAPPER || (part >= GLAY_TABLE_BOX_GRID && part < GLAY_TABLE_BOX_ROW) ? end_part(props, box, after)
        : !data || part || data->grid || data->math || glay__box_flex_container(box) ? NULL : end_child(box, after);
  }
  return named;
}

/* The used value of `page` of `box`, NULL where it is `auto` all the way up: "its used value is the value specified on its nearest ancestor
   with a non-auto value". */
static const GMARK_CSS_Value * used_page(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GMARK_CSS_Value * named = NULL;
  for (; box && !named; box = glay_box_parent(box)) {
    named = page_of(props, box);
  }
  return named;
}

const GMARK_CSS_Value * glay__page_name(const GLAY_FlowProps * props, const GLAY_Box * box, bool after) {
  const GMARK_CSS_Value * named = page_at(props, box, after);
  return named ? named : used_page(props, box);
}

const GMARK_CSS_Value * glay__page_name_from(const GLAY_FlowProps * props, const GLAY_BreakToken * from) {
  for (;;) {
    const GLAY_Box * box = glay_break_token_box(from);
    const size_t count = glay_break_token_child_count(from);
    const uint8_t part = glay__box_table(box)->part;
    const GLAY_BlockModeData * data = block_data(box);
    if (glay_break_token_before(from)) {
      return glay__page_name(props, box, false);
    }
    if (part == GLAY_TABLE_BOX_GRID) {
      const GLAY_Box * row = glay__table_token_row(from);
      return row ? glay__page_name(props, row, false) : used_page(props, box);
    }
    /* The last child is the one its content goes on in. The initial containing block has no block mode. */
    if (!count || glay_break_token_finished(from) || (glay_box_parent(box) && part != GLAY_TABLE_BOX_WRAPPER &&
            (!data || part || data->grid || data->math || glay__box_flex_container(box) || holds_lines(box)))) {
      return used_page(props, box);
    }
    from = glay_break_token_child(from, count - 1);
  }
}

typedef struct StandsAt {
  const GLAY_FlowProps * props;
  uint64_t made;
} StandsAt;

/* Whether the inline size of `box`, in a block container, comes from that container alone and not from what is in the box. */
static bool width_from_outside(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * style = glay_box_anonymous(box) ? NULL : glay__block_style_of(box);
  const GMARK_CSS_Computed_Style * parent = glay_box_parent(box) ? glay__block_style_of(glay_box_parent(box)) : NULL;
  GLAY_AlignPosition at;
  GLAY_AlignSafety safety;
  bool stretch;
  GMARK_CSS_Flow flow, in;
  if (!style) {
    return true;
  }
  flow = gmark_css_computed_flow(style);
  in = parent ? gmark_css_computed_flow(parent) : flow;
  if (glay__box_out_of_flow(box) != GLAY_IN_FLOW || glay__box_floats(box) || gmark_css_flow_axis(&flow, true) != gmark_css_flow_axis(&in, true)) {
    return false;
  }
  for (int i = 0; i < 3; i++) {
    GLAY_SizeValue sv;
    if (glay__read_size(style, glay__axis_property(props, &flow, true, i), &sv, NULL) != GLAY_OK || glay__size_is_intrinsic(sv.kind)) {
      return false;
    }
  }
  glay__justify_self(props, style, parent, &in, &flow, &at, &safety, &stretch);
  return at == GLAY_ALIGN_NORMAL;
}

/* Of one token: nothing in its box that is still to be laid out has changed, but for what a child's token goes on with, which is asked of
   that. */
static bool stands_at(void * user, const GLAY_BreakToken * from) {
  const StandsAt * s = (const StandsAt *)user;
  const GLAY_Box * box = glay_break_token_box(from), * k;
  const GLAY_BlockModeData * data;
  const size_t count = glay_break_token_child_count(from);
  if (glay_break_token_rest(from)) {
    /* It stands for the floats after it too. (Those among lines are in a box that answers for all that is in it.) */
    for (k = glay_box_next_sibling(box); k; k = glay_box_next_sibling(k)) {
      if (glay__box_floats(k) && glay__box_serial(k) > s->made) {
        return false;
      }
    }
  }
  if (glay__box_serial(box) <= s->made) {
    return true;
  }
  /* Something in it changed, before the place or after. The columns of a table and the lines of a flex container may be others for it. */
  data = block_data(box);
  if (glay__box_own(box) > s->made || glay_break_token_before(from) ||
      (glay_box_parent(box) && (!data || glay__box_table(box)->part || data->grid || data->math || glay__box_flex_container(box) ||
                                   holds_lines(box) || !width_from_outside(s->props, box)))) {
    return false;
  }
  if (glay_break_token_finished(from)) {
    return true;
  }
  k = count ? glay_break_token_box(glay_break_token_child(from, count - 1)) : NULL;
  if (!k || glay_box_parent(k) != box) {
    return false;
  }
  while ((k = glay_box_next_sibling(k)) != NULL) {
    if (glay__box_serial(k) > s->made) {
      return false;
    }
  }
  return true;
}

bool glay__break_stands(const GLAY_FlowProps * props, const GLAY_BreakToken * was, const GLAY_BreakToken * from, uint64_t made) {
  StandsAt s = {props, made};
  return glay__break_token_stands(was, from, stands_at, &s);
}

bool glay__page_changes(const GLAY_FlowProps * props, const GLAY_Box * before, const GLAY_Box * after) {
  const GMARK_CSS_Value * a = page_at(props, before, true), * b = page_at(props, after, false);
  if (!a && !b && glay_box_parent(before) == glay_box_parent(after)) {
    return false; /* both have what the boxes round them have */
  }
  a = a ? a : glay__page_name(props, before, true);
  b = b ? b : glay__page_name(props, after, false);
  /* "Page type names are case-sensitive identifiers." */
  return !a || !b ? a != b : a->text.length != b->text.length || memcmp(a->text.data, b->text.data, a->text.length) != 0;
}

/* Whether `page` of a box in `box` names a page. */
static bool names_page(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_first_child(box);
  while (k) {
    if (page_of(props, k)) {
      return true;
    }
    if (glay_box_first_child(k)) {
      k = glay_box_first_child(k);
      continue;
    }
    while (k != box && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = k == box ? NULL : glay_box_next_sibling(k);
  }
  return false;
}

bool glay__break_wish_here(const GLAY_Fragmentainer * f, GLAY_BreakWish * wish) {
  if (wish->force & GLAY_BREAK_NEAREST) {
    wish->force |= GLAY_FRAGMENTATION_BIT(f->kind);
  }
  wish->force &= (uint8_t)((f->unforced ? 0 : GLAY_FRAGMENTATION_BIT(f->kind)) | f->enclosing);
  if (!(wish->force & GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE))) {
    wish->side = GLAY_BREAK_SIDE_ANY;
  }
  return wish->force != 0;
}

/* Whether a box in `box`, which is not divided, asks for a break that the fragmentainer `f` is to give. */
static bool forced_within(const BlockLocal * l, const GLAY_Fragmentainer * f, const GLAY_Box * box) {
  const GLAY_Box * b = box;
  while (b) {
    const GLAY_Box * next = NULL;
    const bool own = b == box;
    /* A break between columns is the inner container's. What is positioned breaks in the flow of its containing block. */
    const bool closed = formula(b) || (glay__multicol_flow(b) && f->kind == GLAY_FRAGMENTATION_COLUMN && glay__multicol_on(l->data->props, glay__block_style_of(b))) ||
        (!own && (glay__box_floats(b) || glay__box_out_of_flow(b) || glay__break_never(l->data->props, &l->flow, &l->brk.within, b)));
    if (!own && !glay_box_anonymous(b) && !glay__box_floats(b) && !glay__box_out_of_flow(b)) {
      for (int after = 0; after < 2; after++) {
        GLAY_BreakWish w = glay__break_wish(l->data->props, glay__block_style_of(b), after != 0);
        if (glay__break_wish_here(f, &w)) {
          return true;
        }
      }
      if (l->brk.pages && f->kind == GLAY_FRAGMENTATION_PAGE && glay__inflow_next(b) && !holds_lines(glay_box_parent(b)) &&
          !glay__box_flex_container(glay_box_parent(b)) && glay__page_changes(l->data->props, b, glay__inflow_next(b))) {
        return true;
      }
    }
    next = closed ? NULL : glay_box_first_child(b);
    while (!next && b != box) {
      next = glay_box_next_sibling(b);
      b = glay_box_parent(b);
    }
    b = next;
  }
  return false;
}

/* What the values that meet between two siblings ask for: "A forced break ... on a first in-flow child box are propagated to
   its container", and on a last one. They are read down from the siblings before either is laid out, so that no layout is
   thrown away for one; a box is in one such chain of each end, so all of them together are read once. Where values name
   different sides, that of the latest in the flow counts. */
static GLAY_BreakWish wish_between(const BlockLocal * l, const GLAY_Box * before, const GLAY_Box * after) {
  GLAY_BreakWish all = glay__break_wish_at(l->data->props, &l->flow, &l->brk.within, before, true);
  if (l->brk.end_taken && before == l->brk.before) {
    memset(&all, 0, sizeof all);
  }
  const GLAY_BreakWish w = glay__break_wish_at(l->data->props, &l->flow, &l->brk.within, after, false);
  all.force |= w.force;
  all.avoid |= w.avoid;
  all.side = w.side ? w.side : all.side;
  if (l->brk.pages && glay__page_changes(l->data->props, before, after)) {
    all.force |= GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE);
  }
  return all;
}

/* ---- where the box is ---- */

GLAY_ClonedEdges glay__fragment_edges(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_BreakToken * from,
    GLAY_Edges * border, GLAY_Edges * padding, bool * clamped) {
  GLAY_ClonedEdges out;
  const bool goes_on = from && !glay_break_token_before(from), ended = goes_on && glay_break_token_ended(from);
  memset(&out, 0, sizeof out);
  if (!ended && style && glay__is_keyword(gmark_css_computed_root(style, props->box_decoration_break), "clone")) {
    out.start = glay_unit_add(border->block_start, padding->block_start, clamped);
    out.end = glay_unit_add(border->block_end, padding->block_end, clamped);
    return out;
  }
  if (goes_on) {
    border->block_start = padding->block_start = glay_unit_zero();
  }
  if (ended) {
    border->block_end = padding->block_end = glay_unit_zero();
  }
  return out;
}

void glay__fragmentainer_within(GLAY_Fragmentainer * f, const GLAY_ClonedEdges * edges, bool * clamped) {
  const GLAY_Unit end = glay_unit_sub(glay_unit_add(f->block_size, f->cloned_end, clamped), edges->start, clamped);
  f->block_offset = glay_unit_sub(f->block_offset, edges->start, clamped);
  f->block_size = glay_unit_max_of(glay_unit_sub(f->block_size, glay_unit_add(edges->start, edges->end, clamped), clamped), glay_unit_zero());
  f->cloned_end = glay_unit_max_of(glay_unit_sub(end, f->block_size, clamped), glay_unit_zero());
  f->cloned_start = glay_unit_add(f->cloned_start, edges->start, clamped);
}

/* What is left of a size that is `now`, of which `done` of `of` is laid out: "progress is recorded as a percentage" (CSS
   Fragmentation 3, 5.1). The pair is exact, so with an unchanged size the pieces add up to it. */
static GLAY_Unit rest_of(GLAY_Unit now, int32_t done, int32_t of) {
  GLAY_Unit part = done >= of && of > 0 ? now
      : glay_unit_to_raw(now) == of || !of ? glay_unit_from_raw(done, NULL) : glay_unit_mul_div(now, done, of, GLAY_ROUND_UP, NULL);
  return glay_unit_max_of(glay_unit_sub(now, part, NULL), glay_unit_zero());
}

GLAY_Unit glay__break_repeated(const GLAY_BreakToken * token) {
  int32_t raw = 0;
  size_t size = 0;
  const void * data = token && !glay_break_token_before(token) ? glay_break_token_data(token, &size) : NULL;
  if (data && size >= sizeof raw) {
    memcpy(&raw, data, sizeof raw);
  }
  return glay_unit_from_raw(raw, NULL);
}

bool glay__block_break_was(GLAY_ModeStep * step, BlockBreakData * was) {
  const GLAY_BreakToken * t = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
  size_t size = 0;
  const void * data = t && !glay_break_token_before(t) ? glay_break_token_data(t, &size) : NULL;
  if (!data || size < sizeof *was) {
    return false;
  }
  memcpy(was, data, sizeof *was);
  return true;
}

/* Its end edges, a scrollbar there among them (Chromium; Firefox prints none). */
static GLAY_Unit end_edges(BlockLocal * l) {
  const GLAY_Unit bar = l->content_block.kind == GLAY_SIZE_DEFINITE ? glay_unit_min_of(l->gutter.block_end, l->bar_block) : l->gutter.block_end;
  return glay_unit_add(glay_unit_add(l->border.block_end, l->padding.block_end, &l->clamped), bar, &l->clamped);
}

/* The box's min-height as it is held: a fieldset of an automatic height has it aside (BlockLocal::fs_min). */
static GLAY_Unit * least_of(BlockLocal * l) {
  return l->fieldset && l->height_auto ? &l->fs_min : &l->min_block;
}

/* A flex item that its row, or its content, makes as high as it is: at least so high in this fragment and those after it. */
static void hold_least(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  if (l->brk.on && l->flex_item && !l->cell && space->flex_block == GLAY_FLEX_BLOCK_LEAST && space->fixed_block.kind == GLAY_SIZE_DEFINITE) {
    const GLAY_Unit edges = glay_unit_add(glay__block_content_block_start(l), end_edges(l), &l->clamped);
    *least_of(l) = glay_unit_max_of(glay_unit_sub(space->fixed_block.value, edges, &l->clamped), glay_unit_zero());
  }
}

GLAY_Result glay__block_break_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const GLAY_BreakToken * t = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
  GLAY_Unit * now[3] = {&l->content_block.value, least_of(l), &l->max_block};
  const void * data;
  size_t size;
  b->on = glay_step_space(step)->fragmentainer.kind != GLAY_FRAGMENTATION_NONE;
  if (b->on && !l->bars_known && l->ov.scroll && glay_unit_cmp(l->ov.thickness, glay_unit_zero()) > 0 &&
      (glay__overflow_inline(&l->ov, &l->flow) == GLAY_OVERFLOW_AUTO || glay__overflow_block(&l->ov, &l->flow) == GLAY_OVERFLOW_AUTO)) {
    /* A scrollbar takes its room in every fragment, or in the last, for what may overflow in another: they are found first, for
       the box whole. */
    b->on = false;
    b->scouts = true;
  }
  if (glay__block_excl_unbroken(step, l)) {
    b->on = false;
    return GLAY_OK;
  }
  b->start = b->on ? glay_step_space(step)->fragmentainer_start : GLAY_FRAGMENTAINER_NOT_START;
  b->pages = glay_step_space(step)->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE;
  b->region = glay_step_space(step)->fragmentainer.kind == GLAY_FRAGMENTATION_REGION;
  b->within = glay_step_space(step)->fragmentainer; /* (what of it is the content's alone, glay__block_break_room() makes it) */
  b->cap = b->took = GLAY_BREAK_APPEAL_PERFECT;
  if (b->on && !glay_box_anonymous(l->box)) {
    b->inside = glay__break_inside(l->data->props, glay__block_style_of(l->box));
    b->exact = b->inside && b->inside != 0xe; /* what kind of context it is in decides */
    b->inside &= GLAY_FRAGMENTATION_BIT(glay_step_space(step)->fragmentainer.kind);
  }
  for (int i = 0; i < 3; i++) {
    b->whole[i] = *now[i];
  }
  b->starts[0] = l->border.block_start;
  b->starts[1] = l->padding.block_start;
  if (b->on) {
    b->cloned = glay__fragment_edges(l->data->props, glay_box_anonymous(l->box) ? NULL : glay__block_style_of(l->box), t, &l->border, &l->padding,
        &l->clamped);
    l->fs_border = l->border.block_start;
  }
  if (!t || glay_break_token_before(t)) {
    hold_least(glay_step_space(step), l);
    b->whole[LEAST] = *least_of(l);
    return GLAY_OK;
  }
  l->gutter.block_start = glay_unit_zero(); /* (a scrollbar's; its content's start is in the first fragment) */
  if (glay_break_token_ended(t)) {
    l->gutter.block_end = glay_unit_zero();
  }
  l->gutter_block = glay_unit_add(l->gutter.block_start, l->gutter.block_end, &l->clamped);
  l->bar_block = glay_unit_min_of(l->bar_block, l->gutter_block);
  l->legend = NULL; /* it is in the first fragment, but for its slices, which are children there */
  data = glay_break_token_data(t, &size);
  if (l->data->flex || l->data->math || l->column_flow ? size < sizeof b->was : size != sizeof b->was && size != sizeof(LinesBreakData)) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box was resumed from another mode's break token", NULL);
  }
  memcpy(&b->was, data, sizeof b->was);
  b->partable = b->on && glay_step_space(step)->fragmentainer.parts &&
                glay_step_space(step)->fragmentainer.parts == glay_box_parent(l->box);
  if (b->on && b->was.through) {
    /* The break was through a slice: the edge that would be repeated here is not (both pinned browsers). */
    if (glay_unit_cmp(b->cloned.start, glay_unit_zero()) > 0) {
      l->border.block_start = l->padding.block_start = glay_unit_zero();
      b->cloned.start = glay_unit_zero();
    }
  }
  if (!l->data->flex && !l->data->math && !l->column_flow && size == sizeof(LinesBreakData)) {
    b->lines_were = ((const LinesBreakData *)data)->lines;
  }
  b->from = t;
  glay__block_excl_passed(l);
  b->run = b->was.run;
  b->trims = glay_break_token_cause(t) == GLAY_BREAK_CAUSE_ROOM;
  for (int i = 0; i < 3; i++) {
    *now[i] = rest_of(*now[i], b->was.done[i], b->was.of[i]);
  }
  if (!glay_break_token_ended(t)) {
    const GLAY_ConstraintSpace * space = glay_step_space(step);
    hold_least(space, l);
    if (b->on && l->flex_item && !l->cell && space->flex_block == GLAY_FLEX_BLOCK_REST && space->fixed_block.kind == GLAY_SIZE_DEFINITE) {
      l->content_block.kind = GLAY_SIZE_DEFINITE;
      l->content_block.value = glay_unit_max_of(
          glay_unit_sub(space->fixed_block.value, glay_unit_add(glay__block_content_block_start(l), end_edges(l), &l->clamped), &l->clamped), glay_unit_zero());
    }
  }
  if (glay_break_token_ended(t)) {
    /* Only what overflows it is left. */
    l->content_block.kind = GLAY_SIZE_DEFINITE;
    l->content_block.value = glay_unit_zero();
  }
  l->fill = l->trim_start = false;
  l->top_adjoins = l->leading = false;
  l->past_first = b->was.past_first != 0;
  return GLAY_OK;
}

/* Whether the box, which clips, ends in this fragmentainer, were it to start at `at` in its formatting context: its height is no matter of
   its content's, or no more than a size that is not. */
static bool ends_clipped(BlockLocal * l, GLAY_Unit at) {
  const BlockBreak * b = &l->brk;
  GLAY_Unit size = l->content_block.kind == GLAY_SIZE_DEFINITE ? l->content_block.value : l->max_block;
  if (l->has_max) {
    size = glay_unit_min_of(size, l->max_block);
  }
  size = glay_unit_add(glay_unit_max_of(size, *least_of(l)), glay_unit_add(glay__block_content_block_start(l), end_edges(l), &l->clamped), &l->clamped);
  return glay_unit_cmp(glay_unit_add(at, size, &l->clamped), glay_unit_add(b->stop, b->cloned.end, &l->clamped)) <= 0;
}

bool glay__block_break_clip_moved(BlockLocal * l, GLAY_Unit at) {
  return l->brk.on && l->brk.clips && ends_clipped(l, at) != l->brk.uncut;
}

void glay__block_break_room(GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  BlockBreak * b = &l->brk;
  if (!b->on) {
    return;
  }
  b->within = space->fragmentainer;
  memset(&b->within.within, 0, sizeof b->within.within); /* (the root of a flow is told it, for itself) */
  b->within.lines_before = 0; /* (they are this box's: a float in it has none) */
  /* Forced breaks in a box with layout containment "do not propagate to the parent" (CSS Containment 2, 3.3; glay__break_wish_at()). */
  b->within.contained = !b->from && (space->fragmentainer.contained || l->contain_layout);
  glay__fragmentainer_within(&b->within, &b->cloned, &l->clamped);
  if (glay_unit_cmp(b->cloned.end, glay_unit_zero()) > 0 && (b->from || l->independent || l->floats.settled) &&
      (l->content_block.kind == GLAY_SIZE_DEFINITE || l->has_max)) {
    /* Where the box itself ends here, no fragment ends at its end edges: what overflows it may lie on them. */
    const GLAY_Unit most = glay_unit_max_of(l->content_block.kind == GLAY_SIZE_DEFINITE ? l->content_block.value : l->max_block, *least_of(l));
    if (glay_unit_cmp(glay_unit_add(b->within.block_offset, glay_unit_add(b->cloned.start, most, &l->clamped), &l->clamped), b->within.block_size) <= 0) {
      b->within.block_size = glay_unit_add(b->within.block_size, b->cloned.end, &l->clamped);
      b->within.cloned_end = space->fragmentainer.cloned_end;
    }
  }
  b->origin = l->independent ? b->within.block_offset
                             : glay_unit_sub(b->within.block_offset, space->bfc_offset.block_offset, &l->clamped);
  b->stop = b->end = glay_unit_sub(b->within.block_size, b->origin, &l->clamped);
  b->clips = glay__overflow_block(&l->ov, &l->flow) != GLAY_OVERFLOW_VISIBLE && !l->ratio_floor && !l->cell &&
      (l->content_block.kind == GLAY_SIZE_DEFINITE || l->has_max);
  if (b->clips || b->parted.uncut) {
    b->exact = true;
    b->uncut = b->parted.uncut || ends_clipped(l, glay__block_starts_at(l, &l->strut));
  }
  if (b->uncut) {
    /* What is past the end of a box that clips is not shown in a later fragmentainer either: where the box ends, nothing in it is divided,
       nor is a break forced (both browsers). */
    const GLAY_Unit most = glay_unit_from_raw(GLAY_UNIT_MAX_RAW / 2, NULL);
    b->within.endless = b->within.unforced = true;
    b->within.enclosing = 0;
    b->within.cloned_end = glay_unit_zero();
    b->within.block_size = most;
    b->end = glay_unit_sub(most, b->origin, &l->clamped);
  }
}

static void overhangs_ref(void * record) {
  gcu_atomic_size_fetch_add(&((BlockOverhangs *)record)->refs, 1);
}

static void overhangs_unref(void * record) {
  BlockOverhangs * o = (BlockOverhangs *)record;
  if (o && gcu_atomic_size_fetch_sub(&o->refs, 1) == 1) {
    const GLAY_Allocator * a = o->allocator;
    for (size_t i = 0; i < o->count; i++) {
      glay_fragment_unref((GLAY_Fragment *)glay__mutable(o->items[i].fragment));
    }
    a->free_fn(a->ctx, o->items);
    a->free_fn(a->ctx, o);
  }
}

void glay__block_break_free(const GLAY_Allocator * a, BlockLocal * l) {
  BlockBreak * b = &l->brk;
  for (size_t i = 0; i < b->beside_count; i++) {
    glay_break_token_unref(b->beside[i]);
  }
  a->free_fn(a->ctx, b->beside);
  overhangs_unref(b->over);
  glay_break_token_unref(b->next);
  glay_break_token_unref(b->token);
  glay_break_token_unref(b->parted_from);
  glay_break_point_unref(b->inner);
  glay_break_point_unref(b->best);
  glay_break_point_unref(b->parted.point);
  glay_break_point_unref(b->float_stop);
  glay__positioned_free(a, l);
}

/* ---- the best break (CSS Fragmentation 3, 4.4) ----

   Every box compares the breaks in it that it passed with those it took, by what each is in that box, and answers the best of
   them, which `break-inside: avoid` of the box itself then makes no better than avoided: so of two breaks an outer box
   avoids, one that an inner box avoids too, or that the siblings around it do, is the worse. The root goes back once. */

static GLAY_BreakAppeal worse_of(GLAY_BreakAppeal a, GLAY_BreakAppeal b) {
  return a < b ? a : b;
}

/* A break point was passed: before the current child, or `inner` in it. Of points as good the last counts. */
static void point_passed(BlockBreak * b, GLAY_BreakAppeal appeal, GLAY_BreakPoint * inner) {
  appeal = worse_of(appeal, b->cap);
  if (b->back || (b->passed && glay__break_better(b->best_appeal, appeal))) {
    return;
  }
  glay_break_point_unref(b->inner);
  b->inner = glay_break_point_ref(inner);
  b->passed = true;
  b->best_appeal = appeal;
  b->best_index = b->index;
}

/* A break was taken, as good as `appeal` in this box; `inner` is a better one the current child passed before it. */
static void break_taken(const GLAY_ConstraintSpace * space, BlockLocal * l, GLAY_BreakAppeal appeal, bool forced, GLAY_BreakPoint * inner) {
  BlockBreak * b = &l->brk;
  if (b->back) {
    return;
  }
  if (inner) {
    point_passed(b, glay_break_point_appeal(inner), inner);
  }
  b->back = inner || (b->passed && glay__break_better(b->best_appeal, appeal));
  if (b->inside && !forced) {
    appeal = worse_of(appeal, GLAY_BREAK_APPEAL_AVOIDED);
  }
  b->took = worse_of(b->took, appeal);
  b->avoided = b->avoided || appeal == GLAY_BREAK_APPEAL_AVOIDED;
  if (!b->back && space->fragmentainer_start == GLAY_FRAGMENTAINER_NOT_START) {
    /* A box around this one may know a better one before it, which no later point here is an answer to. */
    b->cap = worse_of(b->cap, appeal);
  }
}

/* `more` room would have let something further in. */
static void short_of(BlockBreak * b, GLAY_Unit more) {
  if (glay_unit_cmp(more, glay_unit_zero()) > 0 && (!b->has_shortage || glay_unit_cmp(more, b->shortage) < 0)) {
    b->has_shortage = true;
    b->shortage = more;
  }
}

/* Whether a break in the box would make it longer, and so give what follows it more room: not where its height is given, or its
   max-height is met. */
static bool can_grow(const BlockLocal * l) {
  return l->content_block.kind != GLAY_SIZE_DEFINITE && !(l->has_max && glay_unit_cmp(l->brk.content, l->max_block) >= 0);
}

/* Whether floats keep the child, the first of its box, off the box's start edge: "if there is a (non-zero) gap between them", a
   break may be in that (4.1, class C). */
static bool in_gap(BlockLocal * l) {
  return !l->brk.placed && l->floats.ask.cleared && !glay__block_break_resumes(l) &&
      glay_unit_cmp(l->floats.ask.top, glay_unit_add(glay__block_starts_at(l, &l->strut), glay__block_content_block_start(l), &l->clamped)) > 0;
}

/* Whether the column yields what would begin the box here: nothing of the box is in it yet, and it began in an earlier one, so that it can
   go on without that. (One that begins here moves.) */
static bool yields(const BlockLocal * l) {
  return l->brk.within.yields && l->brk.from && !l->brk.placed;
}

/* The child is placed, or begins the next fragmentainer: what it says of its breaks. `top` is where it starts in this box. */
static void child_breaks(const GLAY_ConstraintSpace * space, BlockLocal * l, const GLAY_LayoutResult * res, Kind kind, GLAY_Unit high) {
  const bool breaks_inside = kind == BREAKS;
  BlockBreak * b = &l->brk;
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_BreakToken * token = glay_fragment_break_token(glay_layout_result_fragment(res)), * resumed = glay__block_break_resumes(l);
  const GLAY_BreakToken * t = token && glay_break_token_positioned(token) ? NULL : token; /* (no flow is divided for a positioned box) */
  const GLAY_BreakAppeal appeal = b->avoid ? GLAY_BREAK_APPEAL_AVOIDED : GLAY_BREAK_APPEAL_PERFECT;
  const bool first = b->placed && !resumed &&
      glay_unit_cmp(glay_unit_add(l->floats.ask.top, b->origin, &l->clamped), glay_unit_zero()) <= 0;
  if (b->placed && !resumed) {
    /* Between two siblings (class A of 4.1). */
    if (!first) {
      point_passed(b, appeal, NULL);
    }
    if (glay_unit_cmp(l->floats.ask.at, glay_unit_zero()) <= 0) {
      b->exact = true; /* which of the two depends on where the box is */
    }
  }
  else if (in_gap(l) || (yields(l) && !resumed)) {
    point_passed(b, GLAY_BREAK_APPEAL_PERFECT, NULL);
  }
  b->tallest = glay_unit_max_of(b->tallest, breaks_inside ? o->tallest_unbreakable : high);
  if (breaks_inside && t) {
    break_taken(space, l, o->break_appeal, glay_break_token_cause(t) != GLAY_BREAK_CAUSE_ROOM, o->best_break);
  }
  else if (breaks_inside && o->best_break) {
    /* In a child that goes on from an earlier fragmentainer both browsers rather take an avoided break after it. */
    point_passed(b, resumed ? worse_of(glay_break_point_appeal(o->best_break), GLAY_BREAK_APPEAL_AVOIDED)
                            : glay_break_point_appeal(o->best_break), o->best_break);
  }
  if (first && !(b->passed && b->best_index == b->index && !glay__break_better(appeal, b->best_appeal))) {
    /* After boxes of no height, where the fragmentainer starts: no better than a break in the second, which would break in the next
       one too, or than a point passed in it. For one after it the text leaves open whether anything is gained, and Chromium takes it. */
    point_passed(b, appeal, NULL);
  }
  b->cut_anywhere = b->cut_anywhere || (breaks_inside && o->cut_anywhere);
  b->trims_breaks = b->trims_breaks || o->trims_breaks;
  b->avoided = b->avoided || (breaks_inside && o->avoided);
  b->few_widows = b->few_widows || (breaks_inside && o->few_widows);
  if (breaks_inside && o->has_shortage) {
    short_of(b, o->shortage);
  }
}

/* Where in its fragmentainer the box starts. */
static GLAY_Unit own_place(BlockLocal * l) {
  return glay_unit_add(glay_unit_add(glay__block_starts_at(l, &l->strut), l->brk.origin, &l->clamped), l->brk.cloned.start, &l->clamped);
}

/* Whether the box may be moved whole to the next fragmentainer: it begins here, not at the very start, and a break is possible
   before it. Its start is settled. In a column that yields one is at the very start too. */
static bool may_move(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  return !l->brk.from && (space->fragmentainer.yields ||
      (space->fragmentainer_start == GLAY_FRAGMENTAINER_NOT_START && glay_unit_cmp(own_place(l), glay_unit_zero()) > 0));
}

/* Whether what begins the box stays with it (GLAY_ConstraintSpace::fragmentainer_held): the box's block size, or that of one
   it begins, is no matter of the content's, or no more than a size that is not, and ends in this fragmentainer. Definite: how
   much lower the box may start for that. */
static GLAY_Size held(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  GLAY_Size out = space->fragmentainer_held;
  const GLAY_Unit start = glay__block_starts_at(l, &l->strut);
  GLAY_Unit size, left;
  if (l->brk.from) {
    memset(&out, 0, sizeof out);
    return out;
  }
  if (out.kind == GLAY_SIZE_DEFINITE && !l->independent) {
    out.value = glay_unit_sub(out.value, glay_unit_sub(start, space->bfc_offset.block_offset, &l->clamped), &l->clamped);
  }
  if (l->content_block.kind == GLAY_SIZE_DEFINITE && !l->ratio_floor) {
    size = l->content_block.value;
  }
  else if (l->has_max) {
    size = glay_unit_max_of(l->max_block, l->min_block);
  }
  else {
    size = glay_unit_max();
  }
  if (glay_unit_cmp(size, glay_unit_max()) < 0) {
    size = glay_unit_add(glay_unit_add(size, glay__block_content_block_start(l), &l->clamped),
        end_edges(l), &l->clamped);
    left = glay_unit_sub(glay_unit_add(l->brk.stop, l->brk.cloned.end, &l->clamped), glay_unit_add(start, size, &l->clamped), &l->clamped);
    if (out.kind != GLAY_SIZE_DEFINITE || glay_unit_cmp(left, out.value) > 0) {
      out.kind = GLAY_SIZE_DEFINITE;
      out.value = left;
    }
  }
  if (out.kind == GLAY_SIZE_DEFINITE && (l->independent || l->floats.settled)) {
    /* It starts where it does whatever its content's margins are. */
    if (glay_unit_cmp(out.value, glay_unit_zero()) < 0) {
      memset(&out, 0, sizeof out);
    }
    else {
      out.value = glay_unit_max();
    }
  }
  return out;
}

static bool holds(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  GLAY_Size h = held(space, l);
  return h.kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(h.value, glay_unit_zero()) >= 0;
}

bool glay__block_break_holds(GLAY_ModeStep * step, BlockLocal * l) {
  return holds(glay_step_space(step), l);
}

/* ---- children ---- */

/* Whether nothing is between the box's own start and the margin of the current child: it collapses with the box's, or the box is
   the root of the fragmented flow, which has none. */
static bool start_open(const BlockLocal * l) {
  return l->independent ? !l->brk.placed && glay_unit_cmp(glay_unit_add(l->border.block_start, l->padding.block_start, NULL), glay_unit_zero()) == 0
                        : l->leading;
}

/* What precedes the margin of the current child: a break the box goes on after, or, where the box's own margin is still open to
   those in it, what precedes the box. */
static GLAY_FragmentainerStart margin_after(const BlockLocal * l) {
  const BlockBreak * b = &l->brk;
  if (b->from) {
    return b->trims ? GLAY_FRAGMENTAINER_AFTER_UNFORCED : l->placed ? GLAY_FRAGMENTAINER_NOT_START : GLAY_FRAGMENTAINER_AFTER_FORCED;
  }
  return start_open(l) && b->start != GLAY_FRAGMENTAINER_AFTER_EDGES && b->start != GLAY_FRAGMENTAINER_FIXED ? (GLAY_FragmentainerStart)b->start : GLAY_FRAGMENTAINER_NOT_START;
}

/* "keep: Margins adjoining a fragmentation break are not truncated. discard: ... are always truncated, including at the start and
   end of a fragmentation context" (CSS Fragmentation 4, 5.2); `auto` truncates after an unforced break alone. */
static bool cuts(const BlockLocal * l) {
  const GLAY_FragmentainerStart start = margin_after(l);
  const GMARK_CSS_Value * v;
  if (start == GLAY_FRAGMENTAINER_NOT_START) {
    return false;
  }
  v = glay_box_anonymous(l->child) && !glay__table_wrapper(l->child) ? NULL
      : gmark_css_computed_root(glay__block_style_of(l->child), l->data->props->margin_break);
  if (v && glay__is_keyword(v, "discard")) {
    return true;
  }
  return start == GLAY_FRAGMENTAINER_AFTER_UNFORCED && !(v && glay__is_keyword(v, "keep"));
}

void glay__block_break_cut(BlockLocal * l) {
  if (!l->brk.from && l->leading && !l->independent && (glay_unit_cmp(l->child_margin_start, glay_unit_zero()) != 0 ||
      glay_unit_cmp(l->child_margin_end, glay_unit_zero()) != 0)) {
    l->brk.reads_start = true;
  }
  if (cuts(l)) {
    /* (Asked again, it is cut already.) */
    l->child_margin_cut = glay_unit_cmp(l->child_margin_start, glay_unit_zero()) ? l->child_margin_start : l->child_margin_cut;
    l->child_margin_start = glay_unit_zero();
  }
}

bool glay__block_break_truncates(const BlockLocal * l) {
  return l->brk.on && (glay__block_break_resumes(l) || cuts(l));
}

bool glay__block_break_cuts_all(const BlockLocal * l) {
  /* A child told what precedes it cuts the margins in it itself, each by its own `margin-break`. */
  return l->brk.on && margin_after(l) == GLAY_FRAGMENTAINER_AFTER_UNFORCED && (l->brk.placed || !breaks(l, l->child)) && cuts(l);
}

const GLAY_BreakToken * glay__block_break_resumes(const BlockLocal * l) {
  const BlockBreak * b = &l->brk;
  const GLAY_BreakToken * t = b->parted_from ? b->parted_from
      : b->from && b->at < glay_break_token_child_count(b->from) ? glay_break_token_child(b->from, b->at) : NULL;
  return t && glay_break_token_box(t) == l->child && !glay_break_token_before(t) ? t : NULL;
}

void glay__block_break_at(BlockLocal * l) {
  const GLAY_BreakToken * t = l->child ? glay__block_break_resumes(l) : NULL;
  l->pos = t && glay__box_floats(l->child) ? glay_unit_zero() : !t || !glay_break_token_ended(t) ? l->brk.after
      : breaks(l, l->child) ? glay_unit_zero() : glay_unit_neg(glay_break_token_consumed_block_size(t));
}

/* Whether floats keep the box, which goes on, down to the fragmentainer's end: it has nothing in it, and goes on once they have ended. */
static bool past_all(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  return l->brk.from && l->brk.start == GLAY_FRAGMENTAINER_NOT_START && glay_unit_cmp(own_place(l), space->fragmentainer.block_size) >= 0;
}

/* Whether the first line of `box` after a break, or the last one before it (`end`), is trimmed there. */
static bool trims_at(const BlockLocal * l, const GLAY_Box * box, bool end) {
  GLAY_InlineEnv * env = l->data->inl;
  bool is;
  env->after_spanner = l->brk.on && l->brk.within.after_spanner;
  env->before_spanner = l->brk.on && l->brk.within.before_spanner;
  is = end ? glay__inline_trims_before_break(env, box) : glay__inline_trims_after_break(env, box);
  env->after_spanner = env->before_spanner = false;
  return is;
}

void glay__block_break_ask(GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_BreakToken * t = glay__block_break_resumes(l);
  BlockBreak * b = &l->brk;
  GLAY_ConstraintSpace * cs = &l->child_space;
  if (breaks(l, l->child) && l->lines.trial != l->child) {
    cs->fragmentainer = b->within;
    cs->placed = space->placed;
    cs->fragmentainer.block_offset = glay_unit_add(b->origin, cs->bfc_offset.block_offset, &l->clamped);
    cs->fragmentainer.spanners = space->fragmentainer.spanners && glay__block_shares_context(l->child);
    cs->fragmentainer.spanned = cs->fragmentainer.spanners && space->fragmentainer.spanned;
    cs->fragmentainer.spanner = cs->fragmentainer.spanners ? space->fragmentainer.spanner : NULL;
    cs->fragmentainer.contained = b->within.contained && !b->placed && !b->before;
    cs->fragmentainer.lines_before = glay_box_anonymous(l->child) ? (b->run + 1) / 2 : 0;
    cs->fragmentainer.parts = !l->data->flex && !l->data->math && !l->data->wrapper && !l->column_flow ? l->box : NULL;
    if (b->placed) {
      cs->fragmentainer_start = GLAY_FRAGMENTAINER_NOT_START;
    }
    else if (b->from) {
      cs->fragmentainer_start = b->trims ? GLAY_FRAGMENTAINER_AFTER_UNFORCED : GLAY_FRAGMENTAINER_AFTER_FORCED;
    }
    else {
      /* What the child cannot break before, this box can, unless it is at the very start itself: nothing would be gained. */
      const GLAY_Unit at = l->independent || l->floats.settled ? own_place(l)
                                                                : glay_unit_add(cs->bfc_offset.block_offset, b->origin, &l->clamped);
      cs->fragmentainer_start = space->fragmentainer_start == GLAY_FRAGMENTAINER_FIXED ? GLAY_FRAGMENTAINER_NOT_START : space->fragmentainer_start;
      if (cs->fragmentainer_start ? !start_open(l) : glay_unit_cmp(at, glay_unit_zero()) <= 0) {
        cs->fragmentainer_start = GLAY_FRAGMENTAINER_AFTER_EDGES;
      }
    }
    /* Floats alone put it lower than the start. They end, so that one that goes to the next fragmentainer has more room at last. (What has no
       formatting context of its own has a margin that adjoins the break, and moves only from the very end.) */
    if ((l->floats.ask.cleared || l->floats.beside.on) &&
        (glay_unit_cmp(cs->fragmentainer.block_offset, b->within.block_size) >= 0 ||
            (!glay__block_shares_context(l->child) && glay_unit_cmp(cs->fragmentainer.block_offset, glay_unit_zero()) > 0))) {
      cs->fragmentainer_start = GLAY_FRAGMENTAINER_NOT_START;
    }
    if (cs->fragmentainer_start && !glay__block_shares_context(l->child)) {
      cs->fragmentainer_start = GLAY_FRAGMENTAINER_AFTER_EDGES; /* its own margin is this box's to cut */
    }
    if (!b->placed) {
      cs->fragmentainer_held = held(space, l);
      if (cs->fragmentainer_held.kind == GLAY_SIZE_DEFINITE && !l->independent && !l->floats.settled) {
        cs->fragmentainer_held.value = glay_unit_sub(cs->fragmentainer_held.value,
            glay_unit_sub(cs->bfc_offset.block_offset, glay__block_starts_at(l, &l->strut), &l->clamped), &l->clamped);
      }
    }
  }
  if (!b->last && !breaks(l, l->child) && trims_at(l, l->child, false)) {
    b->reads_start = true;
    cs->after_break = b->from || space->after_break;
  }
  else if (breaks(l, l->child)) {
    cs->after_break = !b->last && (b->from || space->after_break);
  }
  if (space->stop_at && glay_break_point_place(space->stop_at) == GLAY_BREAK_INSIDE_CHILD && glay_break_point_index(space->stop_at) == b->index) {
    cs->stop_at = glay_break_point_inner(space->stop_at);
  }
  else if (b->parted.point && glay_break_point_box(b->parted.point) == l->child) {
    cs->stop_at = b->parted.point;
  }
  else if (space->stop_at && glay_break_point_place(space->stop_at) == GLAY_BREAK_AFTER_BOX && glay__inline_last_line_child(l->data->inl, l->child)) {
    cs->stop_at = space->stop_at;
  }
  if (t && breaks(l, l->child)) {
    glay_step_resume(step, l->child, cs, t);
  }
  else {
    glay_step_layout(step, l->child, cs);
  }
}

void glay__block_break_edges(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  l->data->inl->after_break = space->after_break || l->brk.from;
  l->data->inl->after_spanner = l->brk.on && space->fragmentainer.after_spanner;
  l->data->inl->before_spanner = l->brk.on && space->fragmentainer.before_spanner;
  l->data->inl->before_break = space->stop_at && glay_break_point_place(space->stop_at) == GLAY_BREAK_AFTER_BOX;
}

void glay__block_break_pass(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  const GLAY_InlineEnv * env = l->data->inl;
  l->child_space.after_break = space->after_break && glay__inline_first_trim_child(env, l->box) == l->child;
  if (space->stop_at && glay_break_point_place(space->stop_at) == GLAY_BREAK_AFTER_BOX && glay__inline_last_line_child(env, l->child)) {
    l->child_space.stop_at = space->stop_at;
  }
}

/* The box's flow stops before l->child, which begins the next fragmentainer; `strut` are the margins before it, which with
   nothing placed yet are the box's own. */
static GLAY_Result stop_before(BlockLocal * l, const GLAY_MarginStrut * strut, GLAY_BreakCause cause, const GLAY_BreakWish * wish,
    GLAY_Error * error) {
  GLAY_BreakTokenInit init;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.box = l->child;
  init.before = true;
  init.cause = cause;
  if (wish) {
    init.wish = *wish;
  }
  if ((r = glay_break_token_create(l->allocator, &init, &l->brk.next, error)) != GLAY_OK) {
    return r;
  }
  if (l->leading) {
    l->leading_strut = *strut;
    l->leading = false;
  }
  l->placed = l->brk.stopped = l->brk.exact = true;
  memset(&l->strut, 0, sizeof l->strut); /* the margins before a break are truncated */
  if (!l->brk.parted.point && l->brk.last && trims_at(l, l->box, true)) {
    l->brk.parted.has_shortage = l->brk.has_shortage;
    l->brk.parted.shortage = l->brk.shortage;
    l->brk.parted.next = l->child;
    l->brk.again = true;
    return glay_break_point_create(l->allocator, l->brk.last, GLAY_BREAK_AFTER_BOX, 0, GLAY_BREAK_APPEAL_PERFECT, NULL, &l->brk.parted.point, error);
  }
  return GLAY_OK;
}

static GLAY_Result beside_add(BlockLocal * l, const GLAY_BreakToken * t, GLAY_Error * error);

/* ---- floats ----

   A float is a flow of its own beside the box's: its token is one of `beside`, before the flow's. "Fragments are processed following
   the same rules that apply to continuous media" (CSS Fragmentation 3, 5.1), so what goes on of one is placed as a float is that comes
   first in the box, and is in the way of those after it. */

/* The token the box goes on from whose turn it is, where it stands for more floats than one; NULL: it does not. */
static const GLAY_BreakToken * waits_at(const BlockLocal * l) {
  const BlockBreak * b = &l->brk;
  const GLAY_BreakToken * t = b->from && b->at < glay_break_token_child_count(b->from) ? glay_break_token_child(b->from, b->at) : NULL;
  return t && glay_break_token_rest(t) ? t : NULL;
}

/* Whether l->child is one that a token the box goes on from is of, or stands for. */
static bool walking(const BlockLocal * l) {
  const BlockBreak * b = &l->brk;
  return l->child && b->from && b->at < glay_break_token_child_count(b->from) &&
      (glay_break_token_box(glay_break_token_child(b->from, b->at)) == l->child || (waits_at(l) && glay__box_floats(l->child)));
}

static bool float_side_of(const BlockLocal * l, const GLAY_Box * box, GLAY_ExclusionSide * side) {
  return l->data->inl && glay__float_side(gmark_css_computed_root(glay__block_style_of(box), l->data->inl->p.float_), &l->flow, side);
}

/* `b->left` is of what waits from l->child on, which waits_at() stands for. */
static void waits_read(BlockLocal * l, const GLAY_BreakToken * t) {
  BlockBreak * b = &l->brk;
  size_t size = 0;
  const void * data = glay_break_token_data(t, &size);
  if (l->child == glay_break_token_box(t) && b->walked != l->child) {
    memset(b->left, 0, sizeof b->left);
    if (size == sizeof b->left) {
      memcpy(b->left, data, size);
    }
    b->walked = l->child;
  }
}

/* The float after l->child, which has its place now, that waits_at() stands for; NULL: none is left. */
static const GLAY_Box * waits_next(BlockLocal * l) {
  BlockBreak * b = &l->brk;
  const GLAY_BreakToken * t = waits_at(l);
  const GLAY_Box * box = l->child;
  GLAY_ExclusionSide side = GLAY_EXCLUSION_INLINE_START;
  if (!t) {
    return NULL;
  }
  waits_read(l, t);
  if (float_side_of(l, box, &side) && b->left[side == GLAY_EXCLUSION_INLINE_END]) {
    b->left[side == GLAY_EXCLUSION_INLINE_END]--;
  }
  if (!b->left[0] && !b->left[1]) {
    return NULL;
  }
  if (glay__inline_owner(l->data->inl, l->box)) {
    return glay__inline_next_float(l->data->inl, l->box, box);
  }
  do {
    box = glay_box_next_sibling(box);
  } while (box && !glay__box_floats(box));
  return box;
}

/* The floats from `box` on wait, so many at each side, after those that do. */
static void waits_add(BlockLocal * l, const GLAY_Box * box, uint32_t start, uint32_t end) {
  BlockBreak * b = &l->brk;
  b->waits = b->waits ? b->waits : box;
  b->waiting[0] += start;
  b->waiting[1] += end;
}

GLAY_Result glay__block_break_float_next(BlockLocal * l, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const size_t n = b->from ? glay_break_token_child_count(b->from) : 0;
  glay_break_point_unref(b->float_stop);
  b->float_stop = NULL;
  b->float_moved = false;
  if (walking(l)) {
    const GLAY_Box * next = waits_next(l);
    if (next) {
      l->child = next;
      glay__block_break_at(l);
      return GLAY_OK;
    }
    b->at++;
    l->child = b->at < n ? glay_break_token_box(glay_break_token_child(b->from, b->at)) : NULL;
    glay__block_break_at(l);
    return GLAY_OK;
  }
  return glay__block_in_flow_noting(l, glay_box_next_sibling(l->child), &l->child, error);
}

/* The floats that wait are one token, before any other that is kept from now on. */
static GLAY_Result waits_end(BlockLocal * l, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  GLAY_BreakToken * made = NULL;
  GLAY_BreakTokenInit init;
  GLAY_Result r;
  if (!b->waits) {
    return GLAY_OK;
  }
  memset(&init, 0, sizeof init);
  init.box = b->waits;
  init.before = init.rest = true;
  init.data = b->waiting;
  init.data_size = sizeof b->waiting;
  init.cause = b->waits_wish.force ? GLAY_BREAK_CAUSE_FORCED : GLAY_BREAK_CAUSE_ROOM;
  init.wish = b->waits_wish;
  if ((r = glay_break_token_create(l->allocator, &init, &made, error)) == GLAY_OK) {
    b->waits = NULL;
    memset(&b->waits_wish, 0, sizeof b->waits_wish);
    memset(b->waiting, 0, sizeof b->waiting);
    r = beside_add(l, made, error);
    glay_break_token_unref(made);
  }
  return r;
}

static unsigned side_bit(GLAY_ExclusionSide side) {
  return side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
}

/* Tell those after them of floats on `sides` that go on, and of one that was put off. */
static GLAY_Result mark(BlockLocal * l, unsigned sides, bool barred, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  GLAY_ExclusionSpace * marked = NULL;
  GLAY_Result r = GLAY_OK;
  if ((sides & ~glay__exclusions_go_on(f->space)) || (barred && !glay__exclusions_barred(f->space))) {
    if ((r = glay__exclusions_mark(l->allocator, f->space, sides, barred, &marked, error)) == GLAY_OK) {
      glay_exclusions_unref(f->space);
      f->space = marked;
    }
  }
  return r;
}

/* The current child, a float on `side`, is in the next fragmentainer, and so is every float after it. `wish`: it is for a forced break. */
static GLAY_Result float_off(BlockLocal * l, GLAY_ExclusionSide side, const GLAY_BreakWish * wish, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const GLAY_BreakToken * t = glay__block_break_resumes(l), * all = waits_at(l);
  unsigned sides = side_bit(side);
  GLAY_Result r;
  if (t) {
    if ((r = beside_add(l, t, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (all && walking(l)) {
    /* None of those it stands for is looked at. */
    waits_read(l, all);
    waits_add(l, l->child, b->left[0], b->left[1]);
    sides |= (b->left[0] ? GLAY_EXCLUSION_SIDE_START : 0) | (b->left[1] ? GLAY_EXCLUSION_SIDE_END : 0);
    memset(b->left, 0, sizeof b->left);
  }
  else {
    waits_add(l, l->child, side == GLAY_EXCLUSION_INLINE_START, side == GLAY_EXCLUSION_INLINE_END);
  }
  if ((r = mark(l, sides, true, error)) != GLAY_OK) {
    return r;
  }
  l->floats.reads = b->exact = true;
  if (wish) {
    b->waits_wish = b->waits ? *wish : b->waits_wish;
  }
  else if (b->inside) {
    b->took = worse_of(b->took, GLAY_BREAK_APPEAL_AVOIDED);
  }
  return glay__block_break_float_next(l, error);
}

/* Whether the last box placed ends on a later page: a slice of it is here. */
static bool slice_open(BlockLocal * l) {
  return l->brk.sliced && glay_unit_cmp(glay_unit_add(glay_unit_add(glay__block_starts_at(l, &l->strut), glay__block_content_block_start(l),
      &l->clamped), l->pos, &l->clamped), l->brk.end) > 0;
}

/* Whether a break is forced after the in-flow box before the current child, a float: it is after the break then, as what is in flow is.
   (A `break-before` of its own is not one between boxes in flow, and does nothing.) */
static bool forced_above(BlockLocal * l, const GLAY_Fragmentainer * f, GLAY_BreakWish * w) {
  const BlockBreak * b = &l->brk;
  if (!b->before || b->end_taken) {
    return false;
  }
  *w = glay__break_wish_at(l->data->props, &l->flow, &b->within, b->before, true);
  w->force |= b->end_wish.force;
  w->side = w->side ? w->side : b->end_wish.side;
  return glay__break_wish_here(f, w);
}

/* Put off the floats that come next and may not be here: after one that was, to be clear of one that goes on, or after a forced break. */
static GLAY_Result floats_barred(BlockLocal * l, const GLAY_Fragmentainer * within, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  while (r == GLAY_OK && l->child && glay__box_floats(l->child)) {
    GLAY_ExclusionSide side;
    GLAY_BreakWish wish;
    bool forced;
    if (!float_side_of(l, l->child, &side)) {
      break; /* (which fails where it is laid out) */
    }
    forced = forced_above(l, within, &wish);
    if (!forced && !glay__exclusions_barred(l->floats.space)) {
      break;
    }
    /* (After a sliced box the break is after its last slice.) */
    r = float_off(l, side, forced && !slice_open(l) ? &wish : NULL, error);
  }
  return r;
}

bool glay__block_break_float_kept(const BlockLocal * l) {
  return walking(l) && glay__box_floats(l->child);
}

bool glay__block_break_float_on(const BlockLocal * l) {
  return l->brk.on && !l->clamp_found && (!l->ifc || l->floats.asking || glay__block_break_float_kept(l));
}

/* Both browsers keep an orthogonal float where it stands at the end of a column and slice it at the end of a page, where they move any other
   monolith on. */
static bool cut_at_end(const BlockLocal * l, const GLAY_Box * box) {
  return !glay_box_anonymous(box) && gmark_css_computed_flow(glay__block_style_of(box)).writing_mode != l->flow.writing_mode;
}

void glay__block_break_float_kind(const BlockLocal * l, GLAY_InlineFloat * fl) {
  fl->breaks = l->brk.on && breaks(l, fl->box);
  fl->cut = cut_at_end(l, fl->box);
  fl->forces = fl->breaks && glay__break_forces(l->data->props, &l->flow, &l->brk.within, fl->box);
}

GLAY_Unit glay__block_break_shown(const BlockLocal * l) {
  const GLAY_BreakToken * t = glay__block_break_resumes(l);
  return t && !breaks(l, l->child) ? glay_break_token_consumed_block_size(t) : glay_unit_zero();
}

/* Whether positioned boxes alone go on of the box of `token`: all in flow is laid out, in the boxes in it too, and each of
   those that goes on holds some (a float that goes on holds none). */
static bool positioned_alone(const GLAY_BreakToken * token) {
  const size_t n = glay_break_token_child_count(token);
  bool alone = glay_break_token_finished(token) && (n || glay_break_token_held(token));
  for (size_t i = 0; alone && i < n; i++) {
    alone = positioned_alone(glay_break_token_child(token, i));
  }
  return alone;
}

bool glay__block_break_narrowed(const BlockLocal * l, GLAY_Unit * width, GLAY_Unit * start, bool * positioned) {
  const BlockBreak * b = &l->brk;
  if (!b->on || !b->was.narrowed_at || b->at + 1 != b->was.narrowed_at || !glay__block_break_resumes(l)) {
    return false;
  }
  *width = glay_unit_from_raw(b->was.narrowed, NULL);
  *start = glay_unit_from_raw(b->was.narrowed_start, NULL);
  *positioned = positioned_alone(glay__block_break_resumes(l));
  return true;
}

bool glay__block_break_float_divided(const BlockLocal * l, GLAY_Unit * top, GLAY_Unit * end) {
  if (!glay__block_break_float_on(l) || !breaks(l, l->child)) {
    return false;
  }
  *top = l->brk.float_moved ? glay_unit_max_of(*top, l->brk.float_edge) : *top;
  *end = l->brk.end;
  return true;
}

void glay__block_break_float_ask(GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit edge, GLAY_Unit margin) {
  BlockBreak * b = &l->brk;
  GLAY_ConstraintSpace * cs = &l->child_space;
  const GLAY_BreakToken * t = glay__block_break_resumes(l);
  if (!b->float_moved) {
    b->float_edge = edge;
  }
  if (!breaks(l, l->child)) {
    glay_step_layout(step, l->child, cs);
    return;
  }
  edge = glay_unit_add(b->float_edge, b->origin, &l->clamped);
  cs->fragmentainer = b->within;
  cs->placed = glay_step_space(step)->placed;
  cs->fragmentainer.block_offset = glay_unit_add(edge, margin, &l->clamped);
  cs->fragmentainer.spanners = cs->fragmentainer.spanned = false;
  cs->fragmentainer.spanner = NULL;
  cs->fragmentainer.yields = cs->fragmentainer.yields && t; /* (one that begins goes whole) */
  cs->fragmentainer_start = glay_unit_cmp(edge, glay_unit_zero()) <= 0 ? GLAY_FRAGMENTAINER_AFTER_EDGES : GLAY_FRAGMENTAINER_NOT_START;
  if (cs->fragmentainer_start == GLAY_FRAGMENTAINER_AFTER_EDGES && glay_unit_cmp(cs->fragmentainer.block_offset, b->within.block_size) >= 0) {
    /* Its margin takes all there is, as it would in the next one: it begins with nothing of it here, and goes on without the margin (both
       browsers). */
    cs->fragmentainer.block_offset = b->within.block_size;
    cs->fragmentainer_held.kind = GLAY_SIZE_DEFINITE;
    cs->fragmentainer_held.value = glay_unit_zero();
  }
  cs->stop_at = b->float_stop;
  if (t) {
    glay_step_resume(step, l->child, cs, t);
  }
  else {
    glay_step_layout(step, l->child, cs);
  }
}

/* A float that answered, and where: its border box from `top` to `end`, whether it is at the start of the room, and whether it needs no
   break before it. */
typedef struct FloatThere {
  Kind kind;
  const GLAY_BreakToken * token;
  const GLAY_BreakToken * beside; /* one of nothing but positioned boxes, which break no flow */
  GLAY_BreakPoint * better; /* a better break than the one it took */
  GLAY_Unit top, high, end, reach;
  bool from, at_start, fits, roomy; /* `from`: it has begun; `roomy`: and its end margin has room too */
} FloatThere;

static FloatThere float_there(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Unit edge, const GLAY_Edges * margins) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_Box * box = glay_fragment_box(f);
  const GLAY_BreakToken * from = l->child == box ? glay__block_break_resumes(l) : NULL;
  FloatThere t;
  memset(&t, 0, sizeof t);
  t.kind = kind_of(l, box);
  t.token = glay_fragment_break_token(f);
  t.beside = t.token && glay_break_token_positioned(t.token) ? t.token : NULL;
  t.token = t.beside ? NULL : t.token;
  t.better = t.kind == BREAKS && t.token ? o->best_break : NULL;
  t.top = glay_unit_add(edge, margins->block_start, &l->clamped);
  t.from = from != NULL;
  if (from && t.kind != BREAKS) {
    t.top = glay_unit_sub(t.top, glay_break_token_consumed_block_size(from), &l->clamped);
  }
  t.high = glay_fragment_size_in(f, &l->flow).block_size;
  t.end = glay_unit_add(t.top, t.high, &l->clamped);
  t.at_start = glay_unit_cmp(glay_unit_add(edge, l->brk.origin, &l->clamped), glay_unit_zero()) <= 0;
  /* A whole one is as high as its margin box, which a negative margin makes less than what is seen of it (both browsers). */
  const GLAY_Unit margins_end = glay_unit_add(t.end, margins->block_end, &l->clamped);
  t.fits = t.kind != BREAKS ? glay_unit_cmp(glay_unit_max_of(t.top, glay_unit_min_of(t.end, margins_end)), l->brk.end) <= 0
      : !t.token || (!glay_break_token_before(t.token) &&
                        (t.better ? glay_break_point_appeal(t.better) : o->break_appeal) == GLAY_BREAK_APPEAL_PERFECT);
  t.reach = glay_unit_max_of(t.top, t.kind == BREAKS ? glay_unit_max_of(t.end, margins_end) : margins_end);
  t.roomy = t.fits && ((t.token && !glay_break_token_ended(t.token)) || glay_unit_cmp(t.reach, l->brk.end) <= 0);
  return t;
}

BlockFloatFate glay__block_break_float_judge(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Unit edge, GLAY_Edges * margins, GLAY_Unit * lacks) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const FloatThere t = float_there(l, res, edge, margins);
  const GLAY_Unit zero = glay_unit_zero();
  BlockBreak * b = &l->brk;
  bool goes_on;
  *lacks = zero;
  if (t.kind == BREAKS && !b->float_moved && glay_unit_cmp(edge, b->float_edge) != 0) {
    /* What its own layout made of its width has moved it, or exclusions beside all it is high. (Further down it is no higher.) */
    b->float_moved = true;
    b->float_edge = edge;
    return BLOCK_FLOAT_AGAIN;
  }
  if (!t.at_start && glay_unit_cmp(edge, b->end) >= 0 && glay__exclusions_go_on(l->floats.space)) {
    return BLOCK_FLOAT_LATER; /* below one that goes on is not here, whatever a negative margin would pull up */
  }
  if (!t.roomy && !t.at_start && !((t.from || cut_at_end(l, glay_fragment_box(glay_layout_result_fragment(res)))) && glay_unit_cmp(edge, b->end) < 0)) {
    /* A break before it is better than any in it that is not perfect; one that has begun has none before it. */
    *lacks = t.kind != BREAKS || !t.token ? glay_unit_sub(t.reach, b->end, &l->clamped) : o->has_shortage ? o->shortage : zero;
    return BLOCK_FLOAT_LATER;
  }
  if (t.better && !b->float_stop) {
    b->float_stop = glay_break_point_ref(t.better);
    return BLOCK_FLOAT_AGAIN;
  }
  goes_on = t.kind == BREAKS ? t.token && !glay_break_token_ended(t.token) : !t.fits && b->pages && t.kind == WHOLE;
  if (goes_on) {
    margins->block_end = zero; /* it is in its last fragment, all of it, room or none (both browsers) */
  }
  return goes_on ? BLOCK_FLOAT_GOES_ON : BLOCK_FLOAT_HERE;
}

GLAY_Unit glay__block_break_float_left(const BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Unit end) {
  const GLAY_BreakToken * token = glay_fragment_break_token(glay_layout_result_fragment(res));
  BlockBreakData data;
  size_t size = 0;
  const void * held = token ? glay_break_token_data(token, &size) : NULL;
  GLAY_Unit left = token ? glay_unit_zero() : glay_unit_sub(end, l->brk.end, NULL);
  if (held && size == sizeof data) {
    memcpy(&data, held, sizeof data);
    left = glay_unit_sub(glay_unit_from_raw(data.of[SIZE], NULL), glay_unit_from_raw(data.done[SIZE], NULL), NULL);
  }
  return glay_unit_max_of(left, glay_unit_from_raw(1, NULL));
}

GLAY_Result glay__block_break_float(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Unit edge, GLAY_ExclusionSide side,
    const GLAY_Edges * margins, BlockFloatFate fate, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_Dependencies * deps = glay_layout_result_deps(res);
  const FloatThere t = float_there(l, res, edge, margins);
  const GLAY_BreakToken * token = t.token;
  const GLAY_Unit own = glay__block_starts_at(l, &l->strut), reach = glay_unit_add(t.end, margins->block_end, &l->clamped);
  GLAY_BreakToken * made = NULL;
  BlockBreak * b = &l->brk;
  GLAY_Result r = GLAY_OK;
  b->tallest = t.kind == WHOLE ? glay_unit_max_of(b->tallest, t.high) : fate == BLOCK_FLOAT_LATER ? b->tallest
      : glay_unit_max_of(b->tallest, o->tallest_unbreakable);
  b->trims_breaks = b->trims_breaks || o->trims_breaks;
  if (t.kind == BREAKS) {
    b->cut_anywhere = b->cut_anywhere || o->cut_anywhere;
    if (fate != BLOCK_FLOAT_LATER) {
      b->avoided = b->avoided || o->avoided;
      b->few_widows = b->few_widows || o->few_widows;
    }
    if (o->has_shortage) {
      short_of(b, o->shortage);
    }
  }
  if (fate == BLOCK_FLOAT_LATER) {
    if (t.kind != BREAKS || !t.token) {
      short_of(b, glay_unit_sub(t.reach, b->end, &l->clamped));
    }
    return float_off(l, side, NULL, error);
  }
  if (token || !t.fits || glay_unit_cmp(reach, b->end) >= 0 || glay_deps_has(deps, GLAY_FIELD_FRAGMENTAINER_START) ||
      (t.kind == BREAKS && !(deps->loose & (1u << GLAY_FIELD_FRAGMENTAINER)))) {
    b->exact = true;
  }
  else {
    b->needed = glay_unit_max_of(b->needed,
        glay_unit_sub(t.kind == BREAKS ? glay_unit_max_of(glay_unit_add(t.top, deps->room, &l->clamped), reach) : glay_unit_max_of(t.end, reach), own, &l->clamped));
  }
  if (fate == BLOCK_FLOAT_GOES_ON && t.kind == WHOLE) {
    GLAY_BreakTokenInit init;
    memset(&init, 0, sizeof init);
    init.box = glay_fragment_box(glay_layout_result_fragment(res));
    init.ended = true;
    init.consumed_block_size = glay_unit_sub(b->end, t.top, &l->clamped);
    if ((r = glay_break_token_create(l->allocator, &init, &made, error)) != GLAY_OK) {
      return r;
    }
    token = made;
  }
  else if (fate == BLOCK_FLOAT_HERE && (!t.fits || glay_unit_cmp(t.reach, b->end) > 0)) {
    b->floats_over = glay_unit_max_of(b->floats_over, glay_unit_sub(t.reach, own, &l->clamped));
  }
  if (token) {
    if ((b->inside || (o->break_appeal == GLAY_BREAK_APPEAL_AVOIDED && !t.from)) && glay_break_token_cause(token) != GLAY_BREAK_CAUSE_FORCED) {
      b->took = worse_of(b->took, GLAY_BREAK_APPEAL_AVOIDED);
    }
    r = beside_add(l, token, error);
    glay_break_token_unref(made);
  }
  else if (t.beside) {
    r = beside_add(l, t.beside, error);
  }
  return r;
}

/* Whether the box goes on after l->child, which spans the columns and is laid out. */
static bool spanner_at(const BlockLocal * l) {
  const BlockBreak * b = &l->brk;
  const GLAY_BreakToken * t = b->from && b->at < glay_break_token_child_count(b->from) ? glay_break_token_child(b->from, b->at) : NULL;
  return t && glay_break_token_box(t) == l->child && glay_break_token_before(t) && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_SPANNER;
}

/* l->child spans the columns: the flow stops before it, whose margins do not collapse with those in the columns, and what the box
   has of those is in this one. The container reads from the token what the break there is besides. */
static GLAY_Result stop_spanner(BlockLocal * l, GLAY_Error * error) {
  GLAY_BreakWish w = {0, 0, 0};
  GLAY_Result r;
  if (!glay__block_settle(l, &l->strut)) {
    return GLAY_OK;
  }
  if (l->brk.before) {
    w = wish_between(l, l->brk.before, l->child);
    w.force |= l->brk.end_wish.force;
    w.avoid |= l->brk.end_wish.avoid;
    w.side = w.side ? w.side : l->brk.end_wish.side;
    no_column(&w);
  }
  if (!l->leading) {
    l->pos = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
  }
  if ((r = stop_before(l, &l->strut, GLAY_BREAK_CAUSE_SPANNER, &w, error)) == GLAY_OK) {
    l->child = NULL;
  }
  return r;
}

GLAY_Result glay__block_break_forced(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Fragmentainer * f = &l->brk.within;
  BlockBreak * b = &l->brk;
  GLAY_BreakWish w;
  GLAY_Result r;
  if (b->looked == l->child) {
    return GLAY_OK;
  }
  if (!l->clamp_found && (r = floats_barred(l, f, error)) != GLAY_OK) {
    return r;
  }
  b->looked = l->child;
  b->avoid = false;
  if (!l->child || l->clamp_found || glay__box_floats(l->child)) {
    return GLAY_OK; /* what follows a clamp point is not seen, and breaks nothing */
  }
  if (!glay__block_break_resumes(l) && !glay_box_anonymous(l->child) && glay__exclusions_go_on(l->floats.space)) {
    unsigned sides = 0;
    (void)glay__clear_sides(gmark_css_computed_root(glay__block_style_of(l->child), l->data->props->clear), &l->flow, &sides);
    GLAY_BreakWish above;
    if ((sides & glay__exclusions_go_on(l->floats.space)) && !forced_above(l, f, &above)) {
      /* Below those floats is not in this fragmentainer. */
      l->floats.reads = true;
      if (!glay__block_settle(l, &l->strut)) {
        return GLAY_OK;
      }
      if ((r = stop_before(l, &l->strut, GLAY_BREAK_CAUSE_ROOM, NULL, error)) == GLAY_OK) {
        l->child = NULL;
      }
      return r;
    }
  }
  const bool spans = glay__multicol_spans(l->data->props, l->child) || glay__multicol_spans_region(l->data->props, l->child);
  b->exact = b->exact || spans; /* whether `column-span` has effect here decides */
  if (spans && f->spanners) {
    /* The multi-column container lays it out, which is told nothing of what this box goes round. */
    if (l->excl.set.count && (r = glay__block_refusal_add(l->allocator, l, l->child, "a column spanner in a containing block that has exclusions", "7.Z9", error)) != GLAY_OK) {
      return r;
    }
    if (f->spanned && spanner_at(l)) {
      b->at++;
      b->before = l->child;
      if ((r = glay__block_in_flow_noting(l, glay_box_next_sibling(l->child), &l->child, error)) != GLAY_OK) {
        return r;
      }
      return glay__block_break_forced(step, l, error);
    }
    return stop_spanner(l, error);
  }
  if (!b->before) {
    return GLAY_OK; /* the break before a first child is its parent's, and one a box goes on after has been made */
  }
  w = l->column_flow ? glay__multicol_wish(l) : wish_between(l, b->before, l->child);
  if (!l->column_flow && (f->spanners && glay__multicol_spans(l->data->props, b->before))) {
    no_column(&w); /* a row of columns begins there anyway */
  }
  w.force |= b->end_wish.force;
  w.avoid |= b->end_wish.avoid;
  w.side = w.side ? w.side : b->end_wish.side;
  b->avoid = (w.avoid & GLAY_FRAGMENTATION_BIT(f->kind)) != 0;
  b->exact = b->exact || (w.avoid && w.avoid != 0xe);
  if (!w.force) {
    return GLAY_OK;
  }
  b->exact = true; /* which contexts the box is in decides */
  if (!glay__break_wish_here(f, &w) || !glay__block_settle(l, &l->strut)) {
    return GLAY_OK;
  }
  /* (One after a sliced box is after its last slice: until then the flow stops for want of room.) */
  if ((r = slice_open(l) ? stop_before(l, &l->strut, GLAY_BREAK_CAUSE_ROOM, NULL, error)
                         : stop_before(l, &l->strut, GLAY_BREAK_CAUSE_FORCED, &w, error)) == GLAY_OK) {
    l->child = NULL;
  }
  return r;
}

/* Note how much room of the fragmentainer a child's answer needs, or that it holds in this one alone. */
static void absorb_room(BlockLocal * l, const GLAY_LayoutResult * res, bool breaks_inside, GLAY_Unit end) {
  const GLAY_Dependencies * deps = glay_layout_result_deps(res);
  BlockBreak * b = &l->brk;
  if (breaks_inside && !(deps->loose & (1u << GLAY_FIELD_FRAGMENTAINER))) {
    b->exact = true;
  }
  else if (breaks_inside) {
    end = glay_unit_add(glay_unit_sub(l->child_space.bfc_offset.block_offset, glay__block_starts_at(l, &l->strut), &l->clamped), deps->room,
        &l->clamped);
  }
  b->needed = glay_unit_max_of(b->needed, end);
}

/* The monolithic child, which is placed, ends at `end`, under the end of the fragmentainer. In a column it overflows. On a page
   what does not fit is on the next ones (CSS Fragmentation 3, 4.4, lets a UA slice it), each of which has the box whole, as
   much higher as was shown before. */
/* Where on a page what is in `f`, which no break may divide and which is placed from `top` to `end`, ends: what overflows it too. */
static GLAY_Unit reach_of(BlockLocal * l, Kind kind, const GLAY_Fragment * f, GLAY_Unit top, GLAY_Unit end) {
  const GLAY_LogicalOffset at = {glay_unit_zero(), top};
  const GLAY_LogicalSize in = {l->content_inline, l->brk.end};
  GLAY_LogicalRect all;
  return l->brk.pages && kind == WHOLE && glay__fragment_contribution(f, at, &l->flow, in, NULL, &all, &l->clamped)
             ? glay_unit_max_of(end, glay_unit_add(all.offset.block_offset, all.size.block_size, &l->clamped))
             : end;
}

/* Whether the box has `box-decoration-break: clone`. */
static bool clones(const BlockLocal * l) {
  return !glay_box_anonymous(l->box) &&
         glay__is_keyword(gmark_css_computed_root(glay__block_style_of(l->box), l->data->props->box_decoration_break), "clone");
}

static GLAY_Result overhang_add(BlockLocal * l, const GLAY_Fragment * f, GLAY_Unit at, GLAY_Unit consumed, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const GLAY_Allocator * a = l->allocator;
  BlockOverhangs * o = b->over;
  if (!o) {
    if (!(o = (BlockOverhangs *)a->calloc_fn(a->ctx, 1, sizeof *o))) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping what overflows a box's lines", NULL);
    }
    gcu_atomic_size_store(&o->refs, 1);
    o->allocator = a;
    b->over = o;
  }
  if (o->count == o->capacity) {
    const size_t cap = o->capacity ? o->capacity * 2 : 4;
    BlockOverhang * grown = cap > SIZE_MAX / sizeof *grown ? NULL : (BlockOverhang *)a->realloc_fn(a->ctx, o->items, cap * sizeof *grown);
    if (!grown) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping what overflows a box's lines", NULL);
    }
    o->items = grown;
    o->capacity = cap;
  }
  o->items[o->count].fragment = glay_fragment_ref((GLAY_Fragment *)glay__mutable(f));
  o->items[o->count].at = at;
  o->items[o->count].consumed = consumed;
  o->count++;
  b->exact = true;
  return GLAY_OK;
}

GLAY_Result glay__block_break_overhang(BlockLocal * l, const GLAY_Fragment * f, GLAY_LogicalOffset at, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const GLAY_Unit top = glay_unit_add(glay__block_starts_at(l, &l->strut), at.block_offset, &l->clamped);
  const GLAY_Unit end = glay_unit_add(top, glay_fragment_size_in(f, &l->flow).block_size, &l->clamped);
  const GLAY_Unit last = glay_unit_add(b->end, b->within.cloned_end, &l->clamped);
  if (!b->pages || glay_unit_cmp(top, last) >= 0 || glay_unit_cmp(reach_of(l, WHOLE, f, top, end), last) <= 0) {
    return GLAY_OK;
  }
  return overhang_add(l, f, at.inline_offset, glay_unit_sub(last, top, &l->clamped), error);
}

GLAY_Result glay__block_break_overhangs_resume(BlockLocal * l, GLAY_Error * error) {
  const BlockBreak * b = &l->brk;
  if (!b->from || !b->was.overhangs) {
    return GLAY_OK;
  }
  const BlockOverhangs * o = (const BlockOverhangs *)glay_break_token_record(b->from);
  for (size_t i = 0; o && i < o->count; i++) {
    const BlockOverhang * h = &o->items[i];
    const GLAY_LogicalOffset at = {h->at, glay_unit_sub(glay__block_content_block_start(l), h->consumed, &l->clamped)};
    GLAY_Result r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(h->fragment), at, error);
    if (r != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_set_child_again(l->builder, glay__fragment_builder_child_count(l->builder) - 1);
    glay__fragment_builder_set_child_sliced(l->builder, glay__fragment_builder_child_count(l->builder) - 1);
    if ((r = glay__block_break_overhang(l, h->fragment, at, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

static GLAY_Result slice(BlockLocal * l, Kind kind, GLAY_Unit top, GLAY_Unit end, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  GLAY_BreakTokenInit init;
  GLAY_BreakToken * t = NULL;
  GLAY_Result r;
  const GLAY_Unit last = glay_unit_add(b->end, b->within.cloned_end, &l->clamped); /* (it takes the room of repeated edges first) */
  if (!b->pages || kind != WHOLE || glay_unit_cmp(end, last) <= 0) {
    return GLAY_OK;
  }
  memset(&init, 0, sizeof init);
  init.box = l->child;
  init.ended = true; /* it goes on beside what follows it */
  init.consumed_block_size = glay_unit_sub(last, top, &l->clamped);
  if ((r = glay_break_token_create(l->allocator, &init, &t, error)) == GLAY_OK) {
    r = beside_add(l, t, error);
    glay_break_token_unref(t);
    b->sliced = true;
  }
  return r;
}

GLAY_Result glay__block_break_legend(BlockLocal * l, GLAY_Unit top, GLAY_Unit high, GLAY_Error * error) {
  l->brk.needed = glay_unit_max_of(l->brk.needed, glay_unit_add(top, high, &l->clamped));
  top = glay_unit_add(glay__block_starts_at(l, &l->strut), top, &l->clamped);
  return slice(l, WHOLE, top, glay_unit_add(top, high, &l->clamped), error);
}

GLAY_Result glay__block_break_child(GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res, bool * place, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_BreakToken * t = glay_fragment_break_token(f);
  const Kind kind = kind_of(l, l->child);
  const GLAY_Unit high = glay_fragment_size_in(f, &l->flow).block_size;
  const GLAY_Unit top = l->floats.ask.top, end = glay_unit_add(top, high, &l->clamped);
  const GLAY_Unit reach = reach_of(l, kind, f, top, end);
  BlockBreak * b = &l->brk;
  GLAY_MarginStrut strut = l->strut;
  const GLAY_BreakPoint * at = space->stop_at;
  const GLAY_BreakWish * asks = &glay_layout_result_outputs(res)->break_before; /* (of a break the child alone knows of) */
  const bool told = at && glay_break_point_place(at) == GLAY_BREAK_BEFORE_CHILD && glay_break_point_index(at) == b->index;
  const bool parted = !told && b->parted.point && b->parted.next == l->child;
  if (kind == BREAKS && asks->avoid && !(l->brk.from && glay__block_break_resumes(l))) {
    /* What a container that wraps asks for at its start is known once it has its lines. */
    b->avoid = b->avoid || (asks->avoid & GLAY_FRAGMENTATION_BIT(space->fragmentainer.kind));
    b->exact = b->exact || asks->avoid != 0xe;
    b->start_wish.avoid |= !b->from && !b->placed && !b->within.contained ? asks->avoid : 0;
  }
  absorb_room(l, res, kind == BREAKS, glay_unit_add(l->floats.ask.at, high, &l->clamped));
  if (glay_layout_result_outputs(res)->collapsed_through && cuts(l)) {
    l->child_margin_end = glay_unit_zero(); /* it collapses with the one before it, which adjoins the break */
  }
  if (kind == BREAKS && !b->from && !b->last && glay_deps_has(glay_layout_result_deps(res), GLAY_FIELD_FRAGMENTAINER_START)) {
    b->reads_start = true; /* the child is told what this box is */
  }
  if (!told && !parted && (kind == BREAKS ? !(t && glay_break_token_before(t)) : glay_unit_cmp(glay_unit_max_of(top, end), b->end) <= 0)) {
    child_breaks(space, l, res, kind, high);
    if (glay_unit_cmp(reach, b->end) > 0 && kind == WHOLE) {
      b->exact = true;
      return slice(l, kind, top, reach, error); /* it has room, and what overflows it has not */
    }
    return GLAY_OK;
  }
  b->exact = true;
  if (!told && !parted && l->leading && !l->floats.settled && glay_layout_result_outputs(res)->collapsed_through) {
    child_breaks(space, l, res, kind, high);
    return GLAY_OK; /* it starts where the box does, and margins still to come say where that is */
  }
  if (told) {
    if (in_gap(l)) {
      *place = false;
      return stop_before(l, &l->strut, GLAY_BREAK_CAUSE_ROOM, NULL, error);
    }
    goto stop;
  }
  if (parted) {
    /* The break is where it was, though the line before it is trimmed now. */
    b->has_shortage = b->parted.has_shortage;
    b->shortage = b->parted.shortage;
    break_taken(space, l, b->avoid ? GLAY_BREAK_APPEAL_AVOIDED : GLAY_BREAK_APPEAL_PERFECT, false, NULL);
    goto stop;
  }
  if (glay__line_grid_keep(l)) {
    *place = false; /* a break before it would move it down the next one as well, and so on */
    return GLAY_OK;
  }
  if (kind != BREAKS) {
    short_of(b, glay_unit_sub(glay_unit_max_of(top, end), b->end, &l->clamped));
  }
  else if (glay_layout_result_outputs(res)->has_shortage) {
    short_of(b, glay_layout_result_outputs(res)->shortage);
  }
  if (kind != BREAKS && !b->within.yields && glay_unit_cmp(glay_unit_add(top, b->origin, &l->clamped), glay_unit_zero()) <= 0) {
    child_breaks(space, l, res, WHOLE, high);
    return slice(l, kind, top, reach, error); /* an empty fragmentainer takes it */
  }
  if (in_gap(l)) {
    break_taken(space, l, GLAY_BREAK_APPEAL_PERFECT, false, NULL);
    *place = false;
    return stop_before(l, &l->strut, GLAY_BREAK_CAUSE_ROOM, NULL, error);
  }
  if (!b->placed) {
    if (kind != BREAKS && glay_unit_cmp(top, b->end) <= 0 && holds(space, l)) {
      child_breaks(space, l, res, WHOLE, high);
      return slice(l, kind, top, reach, error); /* the box stays, so what begins it here does: it overflows (Chromium) */
    }
    if (may_move(space, l)) {
      b->push = true;
      b->start_wish = *asks;
      if (kind == BREAKS && glay_layout_result_outputs(res)->best_break) {
        /* It would rather move than break against a rule, which may be the better of the two where a break before it is avoided. */
        GLAY_BreakPoint * inner = glay_layout_result_outputs(res)->best_break;
        point_passed(b, glay_break_point_appeal(inner), inner);
      }
      *place = false;
      return GLAY_OK;
    }
  }
  /* Before a first child there is no break point: where one is taken none is to be had, and content would be lost. */
  {
    /* Nor is a break in one that would rather move, unless this is the better by what it violates: of two as good the last counts. */
    const GLAY_BreakAppeal before = yields(l) ? GLAY_BREAK_APPEAL_PERFECT : !b->placed ? GLAY_BREAK_APPEAL_LAST_RESORT
        : b->avoid ? GLAY_BREAK_APPEAL_AVOIDED : GLAY_BREAK_APPEAL_PERFECT;
    GLAY_BreakPoint * inner = kind == BREAKS ? glay_layout_result_outputs(res)->best_break : NULL;
    break_taken(space, l, before, asks->force != 0, inner && !asks->force && !glay__break_better(before, glay_break_point_appeal(inner)) ? inner : NULL);
  }
stop:
  if (!glay__block_child_trimmed(l)) {
    const GLAY_MarginStrut * inside = &glay_layout_result_outputs(res)->start_margin_strut;
    glay_margin_strut_append(&strut, l->child_margin_start);
    glay_margin_strut_append(&strut, inside->positive);
    glay_margin_strut_append(&strut, inside->negative);
  }
  *place = false;
  return asks->force && !told ? stop_before(l, &strut, GLAY_BREAK_CAUSE_FORCED, asks, error)
                              : stop_before(l, &strut, GLAY_BREAK_CAUSE_ROOM, NULL, error);
}

static GLAY_Result beside_add(BlockLocal * l, const GLAY_BreakToken * t, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  GLAY_Result r = waits_end(l, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (b->beside_count == b->beside_cap) {
    size_t cap = b->beside_cap ? b->beside_cap * 2 : 4;
    GLAY_BreakToken ** grown = cap > SIZE_MAX / sizeof *grown ? NULL
        : (GLAY_BreakToken **)l->allocator->realloc_fn(l->allocator->ctx, b->beside, cap * sizeof *grown);
    if (!grown) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping a box's break tokens", NULL);
    }
    b->beside = grown;
    b->beside_cap = cap;
  }
  b->beside[b->beside_count++] = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
  return GLAY_OK;
}

/* Whether a box that went on from `t`, or one it ends in, had its break after its last child in flow before that: only the floats after the
   break were left of it. */
static bool end_taken(const GLAY_BreakToken * t) {
  while (t && glay_break_token_finished(t) && !glay_break_token_before(t) && glay_break_token_child_count(t)) {
    t = glay_break_token_child(t, glay_break_token_child_count(t) - 1);
    if (glay_break_token_rest(t)) {
      return glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED;
    }
  }
  return false;
}

/* Whether only floats are between the sibling `was` and `box`, or what is out of the flow. */
static bool was_before(const GLAY_Box * was, const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_next_sibling(was);
  while (k && k != box && glay__block_in_flow(k) != k) {
    k = glay_box_next_sibling(k);
  }
  return k == box;
}

/* Whether l->child, which has ended here but for what overflows it, holds the box that ends the row of columns: what follows it is after that. */
static bool holds_spanner(const BlockLocal * l) {
  const GLAY_Box * b = l->brk.within.spanners ? l->brk.within.spanner : NULL;
  while (b && b != l->child && b != l->box) {
    b = glay_box_parent(b);
  }
  return b && b == l->child;
}

/* The child is placed. `orphans` is of "line boxes in a block container" (CSS Fragmentation 3, 3.3), and CSS 2 9.2.1.1 has a block in an inline
   box divide the lines round it into two of those. Both pinned browsers leave a line after such a block that has enough before the block, so
   the lines are counted as one paragraph's. As Chromium counts, blocks in it one after another are a line, but for empty ones. */
static void count_run(BlockLocal * l, const GLAY_Fragment * f) {
  BlockBreak * b = &l->brk;
  if (glay_box_anonymous(l->child)) {
    uint32_t lines = 0;
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      lines += !glay_fragment_box(glay_fragment_child(f, i));
    }
    b->run = lines ? (b->run + 1) / 2 * 2 + lines * 2 : b->run;
  }
  else if (!glay__box_split_in(l->child)) {
    b->run = 0;
  }
  else if (glay_unit_cmp(glay_fragment_size_in(f, &l->flow).block_size, glay_unit_zero()) > 0) {
    b->run |= 1;
  }
}

/* A slice has ended in this fragment of a box whose edges are cloned: it has none at the break the slice went through, and
   both pinned browsers end it here, with its block-end edges, and begin it again below (css-page/monolithic-overflow-032).
   Only where it has such edges, something of it is left and there is room to begin it again. */
static GLAY_Result part_at_slice_end(BlockLocal * l, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  if (!b->partable || !b->pages || !b->was.through || !clones(l) || b->stopped ||
      glay_unit_cmp(glay_unit_add(b->cloned.start, b->cloned.end, &l->clamped), glay_unit_zero()) <= 0) {
    return GLAY_OK;
  }
  const GLAY_Unit end = glay_unit_add(glay_unit_add(glay__block_starts_at(l, &l->strut), glay__block_content_block_start(l), &l->clamped),
      l->pos, &l->clamped);
  const GLAY_Unit again = glay_unit_add(glay_unit_add(end, b->cloned.end, &l->clamped), b->cloned.start, &l->clamped);
  const bool left = l->child || (l->content_block.kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(l->content_block.value, l->pos) > 0);
  if (!left || glay_unit_cmp(again, b->end) >= 0 || (l->child && glay__block_break_resumes(l))) {
    return GLAY_OK;
  }
  b->parting = true;
  if (l->child) {
    GLAY_Result r = stop_before(l, &l->strut, GLAY_BREAK_CAUSE_SLICE_END, NULL, error);
    l->child = NULL;
    return r;
  }
  b->stopped = true;
  return GLAY_OK;
}

GLAY_Result glay__block_break_next(BlockLocal * l, const GLAY_LayoutResult * res, bool * moved, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(res));
  const GLAY_BreakToken * from = glay__block_break_resumes(l);
  /* What spans the columns ends the row of them for all that comes after it in the flow, also after a box that has ended. */
  const bool spanner = t && (glay_break_token_cause(t) == GLAY_BREAK_CAUSE_SPANNER || (glay_break_token_ended(t) && holds_spanner(l)));
  GLAY_Result r;
  if (b->stopped || b->push) {
    l->child = NULL;
    *moved = true;
    return GLAY_OK;
  }
  if (!t && glay__inline_without_lines(l->data->inl, l->child)) {
    /* What is left of an inline box beside a block in it: its line boxes are "treated as not existing" (CSS Inline 3, 2.1), so
       no break is between it and a sibling, and a break value is of the boxes around it. */
    if (b->from && b->at < glay_break_token_child_count(b->from)) {
      b->at++;
    }
    return GLAY_OK;
  }
  if (b->parted_from) {
    glay_break_token_unref(b->parted_from);
    b->parted_from = NULL;
  }
  if (t && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_SLICE_END) {
    /* The child ended below a slice and goes on: it is the next to be placed, below what it has just been. */
    b->parted_from = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
    b->placed = true;
    b->before = NULL;
    b->last = l->child;
    b->index++;
    memset(&l->strut, 0, sizeof l->strut);
    *moved = true;
    return GLAY_OK;
  }
  b->before = l->child;
  b->end_wish = glay_layout_result_outputs(res)->break_after;
  b->end_taken = end_taken(from);
  b->index++;
  if (t && glay_break_token_ended(t) && !spanner) {
    if ((r = beside_add(l, t, error)) != GLAY_OK) {
      return r;
    }
  }
  if (from && glay_break_token_ended(from) && !spanner) {
    /* A flow parallel to the box's own, which begins where the fragmentainer does whatever this one holds; but under a slice. */
    const size_t n = glay_break_token_child_count(b->from);
    const GLAY_Box * was = NULL;
    if (!breaks(l, l->child) && glay_unit_cmp(l->pos, glay_unit_zero()) > 0) { /* (else only what overflows it is left) */
      b->after = glay_unit_max_of(b->after, l->pos);
      b->slice_last = true;
      was = l->child;
    }
    memset(&l->strut, 0, sizeof l->strut);
    l->placed = false;
    l->trail_empty = l->last_inflow = SIZE_MAX;
    b->at++;
    /* (What comes after a box that had ended before one in it that spans the columns has not begun.) */
    l->child = b->at < n ? glay_break_token_box(glay_break_token_child(b->from, b->at))
        : glay_break_token_cause(from) == GLAY_BREAK_CAUSE_SPANNER ? glay__block_in_flow(glay_box_next_sibling(l->child)) : NULL;
    /* Whether a break between the two is forced is read when the slice has ended. */
    b->before = was && l->child && was_before(was, l->child) ? was : NULL;
    b->placed = b->placed || was;
    b->last = was ? was : b->last;
    glay__block_break_at(l);
    if (was && (r = part_at_slice_end(l, error)) != GLAY_OK) {
      return r;
    }
    *moved = true;
    return GLAY_OK;
  }
  b->placed = true;
  count_run(l, glay_layout_result_fragment(res));
  b->last = glay__inline_no_line_of(l->data->inl, l->child) ? b->last : l->child;
  if (glay_layout_result_outputs(res)->ends_with_slice) {
    memset(&l->strut, 0, sizeof l->strut);
    b->slice_last = true;
  }
  else {
    b->slice_last = b->slice_last && !l->placed;
    b->trims = b->trims && !l->placed;
  }
  if (b->from && b->at < glay_break_token_child_count(b->from)) {
    b->at++;
  }
  if (t && (spanner || !glay_break_token_ended(t))) {
    b->next = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
    b->stopped = true;
    memset(&l->strut, 0, sizeof l->strut);
    l->child = NULL;
    *moved = true;
  }
  return GLAY_OK;
}

GLAY_Result glay__block_break_counted(BlockLocal * l, bool * moved, GLAY_Error * error) {
  const GLAY_Box * next = glay_box_next_sibling(l->child);
  GLAY_Result r = GLAY_OK;
  if (!l->brk.on || !l->clamp.active || !l->clamp.breaks || l->clamp.lines) {
    return GLAY_OK;
  }
  if (l->clamp.keeps) {
    r = glay__block_in_flow_noting(l, next, &next, error);
  }
  else {
    const GLAY_Box * follows = glay__block_in_flow(next);
    next = follows || l->clamp.follows ? follows : next; /* a positioned box after the last line is not there but where nothing follows */
    if (!follows && !l->clamp.follows) {
      return GLAY_OK;
    }
  }
  if (r != GLAY_OK) {
    return r;
  }
  l->child = next;
  *moved = true;
  if (next && glay__block_settle(l, &l->strut)) {
    const GLAY_BreakWish wish = {.force = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION)};
    if ((r = stop_before(l, &l->strut, GLAY_BREAK_CAUSE_FORCED, &wish, error)) == GLAY_OK) {
      l->child = NULL;
    }
  }
  return r;
}

/* ---- lines ---- */

bool glay__block_break_lines(GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  BlockBreak * b = &l->brk;
  GLAY_LineBreaks * io = &b->lines;
  const GLAY_Unit top = glay_unit_add(glay__block_starts_at(l, &l->strut), glay__block_content_block_start(l), &l->clamped);
  memset(io, 0, sizeof *io);
  if (b->from && glay_break_token_finished(b->from)) {
    return false;
  }
  io->kind = space->fragmentainer.kind;
  io->spread = space->fragmentainer.spread;
  io->room = glay_unit_sub(b->end, top, &l->clamped);
  io->full = b->within.block_size;
  io->beyond = b->within.cloned_end;
  io->before = glay_unit_add(top, b->origin, &l->clamped);
  /* (That the box's own size ends here keeps a line with it only where its edges are all that is before that: both pinned browsers.) */
  io->yields = b->within.yields;
  io->stays = (!io->yields && glay_unit_cmp(io->before, glay_unit_zero()) <= 0) || (glay_unit_cmp(own_place(l), glay_unit_zero()) <= 0 && holds(space, l));
  io->movable = may_move(space, l);
  io->lines_before = b->from && b->lines_were.byte ? 0 : space->fragmentainer.lines_before; /* (where it goes on, they are its own too) */
  io->most = l->clamp.active && l->clamp.breaks ? l->clamp.lines : 0;
  io->from = b->from && (b->lines_were.byte || b->lines_were.met || b->lines_were.clear || b->lines_were.shown) ? &b->lines_were : NULL;
  if (io->from) {
    io->room = glay_unit_add(io->room, glay_unit_from_raw(b->lines_were.shown, NULL), &l->clamped); /* (from where the lines begin) */
    io->before = glay_unit_sub(io->before, glay_unit_from_raw(b->lines_were.shown, NULL), &l->clamped);
  }
  if (space->stop_at && glay_break_point_box(space->stop_at) == l->box && glay_break_point_place(space->stop_at) == GLAY_BREAK_AFTER_LINES) {
    io->stop = glay_break_point_index(space->stop_at);
    b->exact = true;
  }
  return true;
}

void glay__block_break_floats(BlockLocal * l, GLAY_InlineFloats * floats) {
  const GLAY_LineBreaks * io = &l->brk.lines;
  floats->bounded = true;
  floats->pages = l->brk.pages;
  floats->begin = glay_unit_sub(floats->content.offset.block_offset, io->before, &l->clamped);
  floats->end = glay_unit_add(floats->content.offset.block_offset, io->room, &l->clamped);
}

bool glay__break_forces(const GLAY_FlowProps * props, const GMARK_CSS_Flow * in, const GLAY_Fragmentainer * f, const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_first_child(box);
  if (f && f->kind == GLAY_FRAGMENTATION_PAGE && names_page(props, box)) {
    return true; /* (or may be: whether two names that meet differ is not asked) */
  }
  while (k) {
    const GMARK_CSS_Computed_Style * style = glay_box_anonymous(k) ? NULL : glay__block_style_of(k);
    const uint8_t part = glay__box_table(k)->part;
    if (glay__break_wish(props, style, false).force || glay__break_wish(props, style, true).force) {
      return true;
    }
    if (glay_box_first_child(k) && ((part >= GLAY_TABLE_BOX_GRID && part <= GLAY_TABLE_BOX_ROW) || (!formula(k) && kind_in(props, in, f, k) != WHOLE))) {
      k = glay_box_first_child(k);
      continue;
    }
    while (k != box && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = k == box ? NULL : glay_box_next_sibling(k);
  }
  return false;
}

GLAY_Result glay__block_break_floats_placed(BlockLocal * l, const GLAY_InlineFloats * floats, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  GLAY_Result r;
  b->marks = 0;
  for (size_t i = floats->first; i < floats->placed; i++) {
    const GLAY_InlineFloat * f = &floats->floats[i];
    b->marks |= f->goes_on ? side_bit(f->side) : 0;
    if ((f->asked || kind_of(l, f->box) != BREAKS) &&
        (r = glay__block_break_float(l, l->floats.held[i], f->edge, f->side, &f->margins, f->goes_on ? BLOCK_FLOAT_GOES_ON : BLOCK_FLOAT_HERE, error)) !=
            GLAY_OK) {
      return r;
    }
  }
  if (floats->placed > floats->first) {
    b->needed = glay_unit_max_of(b->needed, floats->reach.block_offset);
  }
  if (floats->put_off && floats->placed < floats->count) {
    const GLAY_InlineFloat * f = &floats->floats[floats->placed];
    b->exact = true;
    if (kind_of(l, f->box) != BREAKS) {
      b->tallest = glay_unit_max_of(b->tallest, glay_fragment_size_in(f->fragment, &l->flow).block_size);
    }
    if (glay_unit_cmp(floats->lacks, glay_unit_zero()) > 0 &&
        (!b->lines.has_shortage || glay_unit_cmp(floats->lacks, b->lines.shortage) < 0)) {
      b->lines.has_shortage = true;
      b->lines.shortage = floats->lacks;
    }
    if (b->inside) {
      b->took = worse_of(b->took, GLAY_BREAK_APPEAL_AVOIDED);
    }
  }
  /* Those the next fragmentainer has go on with the lines there, or with none left beside what follows the paragraph. */
  for (size_t i = floats->placed; i < floats->count; i++) {
    const bool end = floats->floats[i].side == GLAY_EXCLUSION_INLINE_END;
    b->marks |= side_bit(floats->floats[i].side);
    b->bars = true;
    if (!b->lines.broke) {
      waits_add(l, floats->floats[i].box, !end, end);
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__block_break_floats_mark(BlockLocal * l, GLAY_Error * error) {
  return l->brk.on ? mark(l, l->brk.marks, l->brk.bars, error) : GLAY_OK;
}

/* What the lines say of their breaks: the best of those they passed, and the one they took. */
static void lines_break(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  BlockBreak * b = &l->brk;
  const GLAY_LineBreaks * io = &b->lines;
  b->reads_start = b->reads_start || io->reads_first;
  b->trims_breaks = b->trims_breaks || io->trims;
  b->tallest = glay_unit_max_of(b->tallest, glay_unit_max_of(io->tallest, io->letter));
  b->needed = glay_unit_max_of(b->needed, glay_unit_add(glay__block_content_block_start(l), io->letter, &l->clamped));
  if (io->best) {
    b->index = io->best;
    b->after_lines = true;
    point_passed(b, io->best_appeal, NULL);
  }
  if ((io->broke || io->push) && io->has_shortage) {
    short_of(b, io->shortage);
  }
  if (io->broke) {
    b->few_widows = b->few_widows || io->few_widows;
    break_taken(space, l, io->appeal, io->forced, NULL);
    b->mode_forced = io->forced;
  }
}

/* ---- the box's own size ---- */

/* What is left of the fragmentainer from the box's start. */
static GLAY_Unit room(BlockLocal * l) {
  return glay_unit_sub(l->brk.end, glay__block_starts_at(l, &l->strut), &l->clamped);
}

bool glay__block_break_takes(BlockLocal * l, GLAY_Unit size) {
  return !l->brk.on || glay_unit_cmp(size, room(l)) <= 0 || glay_unit_cmp(own_place(l), glay_unit_zero()) > 0;
}

GLAY_Unit glay__block_break_reach(BlockLocal * l, GLAY_Unit content) {
  const BlockBreak * b = &l->brk;
  const GLAY_Unit left = glay_unit_sub(room(l), glay__block_content_block_start(l), &l->clamped);
  const bool lines = l->ifc || l->math;
  const GLAY_Unit shortage = lines ? b->lines.shortage : b->shortage;
  if (!b->stopped || l->clamp_found || !(lines ? b->lines.has_shortage : b->has_shortage) || (b->next && glay_break_token_cause(b->next) != GLAY_BREAK_CAUSE_ROOM)) {
    return content;
  }
  /* It is `shortage` more than the room there was, less what is empty here, and begins at the next fragmentainer's start. */
  return glay_unit_max_of(content, glay_unit_add(left, glay_unit_sub(glay_unit_add(left, shortage, &l->clamped), content, &l->clamped), &l->clamped));
}

bool glay__block_break_spanned(const BlockLocal * l) {
  return l->brk.stopped && l->brk.next && glay_break_token_cause(l->brk.next) == GLAY_BREAK_CAUSE_SPANNER;
}

GLAY_Unit glay__block_break_content(BlockLocal * l, GLAY_Unit content) {
  BlockBreak * b = &l->brk;
  GLAY_Unit left = glay_unit_max_of(glay_unit_sub(room(l), glay__block_content_block_start(l), &l->clamped), l->pos);
  if (b->parting) {
    b->content = glay_unit_max_of(l->pos, glay_unit_zero()); /* it ends with the slice, and goes on */
    b->exact = true;
    return b->content;
  }
  if (l->independent) {
    left = glay_unit_max_of(left, glay_unit_sub(b->floats_over, glay__block_content_block_start(l), &l->clamped));
    b->floats_open = !l->clamp_root && !l->contain_block && glay__exclusions_go_on(l->floats.space);
  }
  const bool spanner = glay__block_break_spanned(l);
  if (spanner || ((b->stopped || b->floats_open) && b->within.endless && (l->content_block.kind != GLAY_SIZE_DEFINITE || l->cell))) {
    /* (A cell's definite height is its row's, which where there is no end is what the cells of the row hold: table.c.) (And so it is before a box that spans the columns, whatever height the box is given: the row of them ends there.) There is no more to fill than what it holds, its least height among that: its fragmentainer ends there. What a column needs for its
       content is found so; the margins before a break are truncated to nothing. */
    const GLAY_Unit from = glay_unit_add(glay__block_starts_at(l, &l->strut), glay__block_content_block_start(l), &l->clamped);
    left = glay_unit_max_of(content, l->pos);
    if (b->floats_open) {
      left = glay_unit_max_of(left, glay_unit_sub(glay__exclusions_end(l->floats.space, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END), from, &l->clamped));
    }
    left = l->height_auto && !spanner ? glay_unit_max_of(left, *least_of(l)) : left;
    b->end = glay_unit_add(from, left, &l->clamped);
  }
  if (b->floats_open) {
    b->content = left;
  }
  if (b->stopped || b->floats_open) {
    /* It goes on: it is more than this fragment holds, but for a max-height. */
    return glay_unit_add(glay_unit_max_of(content, left), glay_unit_from_raw(1, NULL), &l->clamped);
  }
  if (glay_unit_cmp(content, left) > 0) {
    b->exact = true;
    content = left; /* a margin that reaches the break is truncated there */
  }
  b->content = content;
  return content;
}

bool glay__block_break_goes_on(const BlockLocal * l) {
  return l->brk.next || l->brk.stopped || l->brk.lines.broke || l->brk.floats_open;
}

GLAY_Unit glay__block_break_flow(BlockLocal * l, GLAY_Unit content) {
  const BlockBreak * b = &l->brk;
  return b->from && glay_break_token_finished(b->from) && !(l->independent && glay_exclusions_count(l->floats.space)) ? glay_unit_from_raw(b->was.flow, NULL)
                                                       : glay_unit_add(glay_unit_from_raw(b->was.laid, NULL), content, &l->clamped);
}

/* The box's token, once it is known how much of the box is here: `*block_size`, without the end edges it repeats, which come to it. `own`:
   its own size goes on; `edges`: its end edges are here; `ended`: nothing is left of the box itself; `least`: it has the least room there may be. */
static GLAY_Result token_make(const GLAY_ConstraintSpace * space, BlockLocal * l, GLAY_Unit * block_size, bool own, bool edges, bool ended,
    bool least, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const GLAY_Unit zero = glay_unit_zero(), left = room(l), start = glay__block_content_block_start(l);
  const GLAY_Unit ends = glay_unit_sub(end_edges(l), b->cloned.end, &l->clamped);
  const GLAY_Unit before = b->from ? glay_break_token_consumed_block_size(b->from) : zero;
  GLAY_BreakTokenInit init;
  LinesBreakData whole;
  BlockBreakData data;
  GLAY_BreakToken * last;
  GLAY_Unit laid, above, passed, tall;
  GLAY_Result r;
  laid = glay_unit_sub(glay_unit_sub(*block_size, start, &l->clamped), edges ? ends : zero, &l->clamped);
  if (own && b->from && glay_unit_cmp(laid, zero) <= 0 && !past_all(space, l)) {
    laid = glay__least_progress(space->environment); /* its repeated edges leave no room: it goes on by the least a fragmentainer is high */
  }
  /* Cloned edges are not repeated beside a break that a slice goes through, where the box goes on past it: the room of
     the block-end one is the content's. */
  const bool through = b->sliced && !edges && clones(l);
  if (through) {
    laid = glay_unit_add(laid, b->cloned.end, &l->clamped);
  }
  memset(&data, 0, sizeof data);
  for (int i = 0; i < 3; i++) {
    const GLAY_Unit now[3] = {l->content_block.value, *least_of(l), l->max_block};
    if (i == SIZE ? l->content_block.kind == GLAY_SIZE_DEFINITE : i == LEAST || l->has_max) {
      GLAY_Unit left_of = glay_unit_max_of(glay_unit_sub(now[i], glay_unit_max_of(laid, zero), &l->clamped), zero);
      data.of[i] = glay_unit_to_raw(b->whole[i]);
      data.done[i] = glay_unit_to_raw(glay_unit_max_of(glay_unit_sub(b->whole[i], left_of, &l->clamped), zero));
    }
  }
  data.past_first = l->past_first;
  data.run = b->run;
  data.through = through;
  data.overhangs = b->over ? (uint32_t)b->over->count : 0;
  /* Its outside marker is beside its first line, which is still to come. */
  b->owes_marker = l->marker_res && !l->baselines.has_first && (b->next || b->lines.broke);
  data.marker = b->owes_marker;
  if (!edges) {
    l->gutter.block_end = glay_unit_zero(); /* it is in a later fragment */
    l->gutter_block = l->gutter.block_start;
  }
  data.laid = glay_unit_to_raw(glay_unit_add(glay_unit_from_raw(b->was.laid, NULL), glay_unit_max_of(laid, zero), &l->clamped));
  data.flow = glay_unit_to_raw(glay__block_break_flow(l, b->content));
  data.repeated = glay_unit_to_raw(glay_unit_add(glay_unit_from_raw(b->was.repeated, NULL),
      glay_unit_add(b->cloned.start, through ? zero : b->cloned.end, &l->clamped), &l->clamped));
  data.bars = l->ov.scroll ? (uint32_t)(GLAY_BREAK_BARS | (l->inline_bar ? GLAY_BREAK_BAR_INLINE : 0) | (l->block_bar ? GLAY_BREAK_BAR_BLOCK : 0)) : 0;
  data.hold = l->wrap.held ? glay_unit_to_raw(l->wrap.hold) : 0;
  if (l->clamp_root) {
    data.clamp = l->clamp_found ? GLAY_BREAK_CLAMPED : GLAY_BREAK_CLAMPING;
    data.clamp_lines = l->clamp_found ? 0 : l->clamp.lines;
    data.clamp_skip = l->clamp_found ? 0 : l->clamp.skip;
  }
  if ((r = waits_end(l, error)) != GLAY_OK || (b->next && (r = beside_add(l, b->next, error)) != GLAY_OK)) {
    return r;
  }
  for (size_t i = 0; i < b->beside_count && glay__table_wrapper(l->box); i++) {
    if (glay__box_table(glay_break_token_box(b->beside[i]))->part == GLAY_TABLE_BOX_GRID) {
      data.repeated = glay_unit_to_raw(glay__break_repeated(b->beside[i])); /* (the edges of a table are its grid's) */
    }
  }
  memset(&init, 0, sizeof init);
  init.box = l->box;
  init.data = &data;
  init.data_size = sizeof data;
  if (l->ifc) {
    whole.box = data;
    whole.lines = b->lines.to;
    init.data = &whole;
    init.data_size = sizeof whole;
  }
  if (b->mode_data) {
    memcpy(glay__mutable(b->mode_data), &data, sizeof data);
    init.data = b->mode_data;
    init.data_size = b->mode_size;
    init.record = b->mode_record;
    init.record_ref = b->mode_record_ref;
    init.record_unref = b->mode_record_unref;
  }
  if (b->over) {
    init.record = b->over; /* (a box of lines has no record of a mode's) */
    init.record_ref = overhangs_ref;
    init.record_unref = overhangs_unref;
  }
  for (size_t i = 0; i < b->beside_count; i++) {
    if (b->narrowed_box && glay_break_token_box(b->beside[i]) == b->narrowed_box) {
      ((BlockBreakData *)glay__mutable(init.data))->narrowed = glay_unit_to_raw(b->narrowed);
      ((BlockBreakData *)glay__mutable(init.data))->narrowed_at = (uint32_t)i + 1;
      ((BlockBreakData *)glay__mutable(init.data))->narrowed_start = glay_unit_to_raw(b->narrowed_start);
    }
  }
  init.children = b->beside;
  init.child_count = b->beside_count;
  init.finished = !b->next && !b->lines.broke && !(b->mode_data && b->stopped);
  /* A box that ends past the fragmentainer's end, as one in a box of a given height may, has not ended in it: nothing is left of
     it, and what follows comes after it in the next, its margins with it. */
  init.ended = ended;
  if (init.ended && (!init.finished || b->beside_count) && glay__overflow_block(&l->ov, &l->flow) != GLAY_OVERFLOW_VISIBLE && !b->uncut) {
    /* It is as high as its content, so its end was not known before: it is laid out again, as one whose is (glay__block_break_room()). */
    b->again = b->parted.uncut = true;
    return GLAY_OK;
  }
  if (glay_unit_cmp(b->cloned.end, zero) > 0) {
    /* "cloned margins/border/padding at the block-end side are truncated" where what is not divided takes their room (CSS
       Fragmentation 4, 4.4). (Next it would be those at the block-start side; neither browser does that.) */
    const GLAY_Unit both = glay_unit_add(b->cloned.start, b->cloned.end, &l->clamped);
    const GLAY_Unit lack = glay_unit_max_of(glay_unit_sub(both, space->fragmentainer.block_size, &l->clamped), zero); /* `left` has it */
    const GLAY_Unit most = glay_unit_sub(glay_unit_add(left, b->cloned.end, &l->clamped), lack, &l->clamped), with = glay_unit_add(*block_size, b->cloned.end, &l->clamped);
    /* (Both browsers keep them beside a piece of an empty box, which may be as short as a pixel.) */
    *block_size = init.ended || (own && least) || glay_unit_cmp(with, most) <= 0 ? with : glay_unit_max_of(*block_size, most);
  }
  glay_fragment_builder_set_unrepeated_edges(l->builder, b->from && b->was.through && clones(l), through);
  glay__positioned_reach(l, *block_size, ended, &above, &passed, &tall);
  ((BlockBreakData *)glay__mutable(init.data))->above = glay_unit_to_raw(above);
  ((BlockBreakData *)glay__mutable(init.data))->passed = glay_unit_to_raw(passed);
  ((BlockBreakData *)glay__mutable(init.data))->tall = ended ? glay_unit_to_raw(tall) : 0;
  ((BlockBreakData *)glay__mutable(init.data))->fragments = b->from ? b->was.fragments + 1 : 1;
  b->inline_oofs = b->from ? b->was.inline_oofs != 0 : glay__inline_boxes_contain(l);
  ((BlockBreakData *)glay__mutable(init.data))->inline_oofs = b->inline_oofs;
  /* Why its flow goes on is why its child's does. */
  last = b->next ? b->next : (own && !b->floats_open) || !b->beside_count || b->mode_data ? NULL : b->beside[0];
  for (size_t i = 1; last && last != b->next && i < b->beside_count; i++) {
    last = glay_break_token_cause(last) != GLAY_BREAK_CAUSE_FORCED && glay_break_token_cause(b->beside[i]) == GLAY_BREAK_CAUSE_FORCED ? b->beside[i] : last;
  }
  if (b->parting) {
    init.cause = GLAY_BREAK_CAUSE_SLICE_END;
  }
  if (b->mode_forced) {
    init.cause = GLAY_BREAK_CAUSE_FORCED;
    init.wish = b->mode_wish;
  }
  if (last) {
    init.cause = glay_break_token_cause(last);
    init.wish = glay_break_token_wish(last);
  }
  init.consumed_block_size = glay_unit_add(before, glay_unit_max_of(*block_size, zero), &l->clamped);
  if ((r = glay_break_token_create(l->allocator, &init, &b->token, error)) != GLAY_OK) {
    return r;
  }
  glay_fragment_builder_set_break_token(l->builder, b->token);
  return GLAY_OK;
}

GLAY_Result glay__block_break_size(GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit * block_size, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  BlockBreak * b = &l->brk;
  /* (Edges that are repeated are not in this: they have their room beside the content's.) */
  const GLAY_Unit zero = glay_unit_zero(), all = glay_unit_sub(*block_size, b->cloned.end, &l->clamped), left = room(l), start = glay__block_content_block_start(l);
  const GLAY_Unit ends = glay_unit_sub(end_edges(l), b->cloned.end, &l->clamped);
  const GLAY_Unit rest = glay_unit_sub(all, ends, &l->clamped); /* what is left of it but its end edges */
  const GLAY_Unit reached = glay_unit_max_of(glay_unit_add(start, glay_unit_max_of(l->pos, zero), &l->clamped), l->independent ? b->floats_over : zero);
  /* Edges that are repeated and leave no room for anything between them have the least of it that a fragmentainer is high. */
  const GLAY_Unit least = glay_unit_cmp(left, start) <= 0 && glay_unit_cmp(glay_unit_add(b->cloned.start, b->cloned.end, &l->clamped), zero) > 0 ? glay_unit_add(start, glay__least_progress(space->environment), &l->clamped) : zero;
  const GLAY_Unit limit = glay_unit_max_of(glay_unit_max_of(left, least), b->sliced ? start : reached);
  /* (What of it is before the box that spans the columns is not high.) */
  const bool nothing = b->next && glay_break_token_cause(b->next) == GLAY_BREAK_CAUSE_SPANNER && glay_unit_cmp(reached, zero) <= 0;
  const GLAY_Unit offset = own_place(l);
  const GLAY_Unit before = b->from ? glay_break_token_consumed_block_size(b->from) : zero;
  const bool stays = space->fragmentainer_start == GLAY_FRAGMENTAINER_FIXED || (space->fragmentainer_held.kind == GLAY_SIZE_DEFINITE && holds(space, l));
  const bool moves = may_move(space, l) && (glay_unit_cmp(left, zero) <= 0 || !stays);
  const bool open = b->next || b->over || b->beside_count || b->waits || b->lines.broke || (b->mode_data && b->stopped);
  bool own = false, edges = true; /* its own size goes on; its end edges are here */
  GLAY_Result r;
  b->place = offset;
  if (b->from && (r = glay_fragment_builder_set_part(l->builder, GLAY_FRAGMENT_CONTINUED, before, error)) != GLAY_OK) {
    return r;
  }
  if (l->ifc || l->math) {
    lines_break(space, l);
  }
  /* (A line that sticks out of a box of a set height needs its room as well: with less of it the line would be divided off.) */
  b->needed = glay_unit_max_of(glay_unit_max_of(b->needed, all), l->ifc || l->math ? reached : zero);
  if (!open && !b->parting && glay_unit_cmp(all, left) <= 0) {
    return GLAY_OK;
  }
  *block_size = all;
  b->exact = true;
  if (!b->stopped && !b->floats_open) {
    /* (Of a box that starts past the end, what it lacks is itself, not the way to it too: with less than that it is as it is.) */
    short_of(b, glay_unit_sub(all, glay_unit_max_of(left, zero), &l->clamped));
  }
  if (!b->from && glay_unit_cmp(offset, zero) > 0 &&
      (glay_unit_cmp(offset, glay_unit_add(b->within.block_size, b->cloned.start, &l->clamped)) > 0 ||
          (!stays && (glay_unit_cmp(start, left) > 0 || (glay_unit_cmp(left, zero) == 0 && glay_unit_cmp(all, zero) > 0 && !nothing))))) {
    b->push = true; /* not even its start edges have room, and what is before them, a box's own edges at least, stays */
    return GLAY_OK;
  }
  if (b->parting) {
    own = true;
    edges = false;
    *block_size = reached;
  }
  else if (glay_unit_cmp(rest, limit) > 0) {
    own = true;
    edges = false;
    *block_size = limit;
    if (!b->stopped) { /* (else it is the break its flow took) */
      b->cut_anywhere = true;
      break_taken(space, l, GLAY_BREAK_APPEAL_PERFECT, false, NULL);
    }
  }
  else if (glay_unit_cmp(ends, zero) > 0 && glay_unit_cmp(all, limit) > 0 && glay_unit_cmp(glay_unit_add(offset, rest, &l->clamped), zero) > 0) {
    /* Its end edges have no room, and are not divided. Between them and the content before them there is a possible break
       only where a gap is (CSS Fragmentation 3, 4.1, class C), which the last margin is not; else one before them is better,
       and where the box has none in it that is one before the box. */
    const bool gap = open || glay_unit_cmp(rest, glay_unit_add(start, b->content, &l->clamped)) > 0;
    if (moves && !gap && !b->passed) {
      b->push = true;
      return GLAY_OK;
    }
    if (!b->stopped) {
      break_taken(space, l, gap ? GLAY_BREAK_APPEAL_PERFECT : GLAY_BREAK_APPEAL_LAST_RESORT, false, NULL);
    }
    own = true;
    edges = false;
    /* "When a box breaks, its content box extends to fill any remaining fragmentainer extent" (5.3), but what is left of a
       `height` or a `max-height` has no more to give. */
    *block_size = l->content_block.kind == GLAY_SIZE_DEFINITE ? rest
        : l->has_max ? glay_unit_min_of(limit, glay_unit_max_of(rest, glay_unit_add(start, l->max_block, &l->clamped))) : limit;
  }
  if (!own && !open) {
    *block_size = glay_unit_add(all, b->cloned.end, &l->clamped); /* the last edges: they stay with what is not divided */
    return GLAY_OK;
  }
  /* (A box in another was asked before it broke (glay__block_break_child()): this is for the one that the caller lays out.) */
  if (!b->from && b->stopped && glay__block_break_grid(l->box) && glay_unit_cmp(b->cloned.start, zero) == 0 && glay_unit_cmp(start, left) > 0 &&
      glay_unit_cmp(l->pos, zero) <= 0 && glay_unit_cmp(left, zero) > 0) {
    *block_size = left; /* its start edges are divided, and its rows begin below the rest of them (Chromium, in a grid alone) */
  }
  b->ends_later = !edges && glay_unit_cmp(b->cloned.end, zero) == 0;
  return token_make(space, l, block_size, own, edges, !own && glay_unit_cmp(all, left) <= 0, glay_unit_cmp(limit, least) == 0, error);
}

GLAY_Result glay__block_break_hold(GLAY_ModeStep * step, BlockLocal * l, void * held, void (*ref)(void * held), void (*unref)(void * held),
    GLAY_Error * error) {
  if (!l->brk.token && l->brk.icb) {
    GLAY_Result r = glay__icb_token(l, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (!l->brk.token) {
    GLAY_Unit size = glay_unit_sub(l->size.block_size, l->brk.cloned.end, &l->clamped);
    GLAY_Result r = token_make(glay_step_space(step), l, &size, false, true, true, false, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  glay__break_token_hold(l->brk.token, held, ref, unref);
  return GLAY_OK;
}

bool glay__block_break_content_parted(const BlockLocal * l) {
  const BlockBreak * b = &l->brk;
  /* (In a row that breaks every cell's content is at its top, both browsers. A cell comes here in one, or in a row that does not
     for what begins above it: `whole_row`.) */
  return b->on && ((l->cell && !b->within.whole_row) || b->from || b->next || b->beside_count || b->waits || b->lines.broke);
}

GLAY_Result glay__block_break_answer(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps,
    GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const bool placed = l->independent || l->floats.told;
  if (!b->on) {
    glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER, glay_unit_zero()); /* what break it would make was not looked at */
    glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER_START, glay_unit_zero()); /* (it is told of a break only where one counts) */
    glay_deps_exact(deps, GLAY_FIELD_STOP_AT, glay_unit_zero());
    return GLAY_OK;
  }
  glay_deps_exact(deps, GLAY_FIELD_STOP_AT, glay_unit_zero());
  if (b->asked_placed) {
    glay_deps_exact(deps, GLAY_FIELD_PLACED, glay_unit_zero());
  }
  out->ends_with_slice = b->slice_last && !b->stopped && !l->independent && glay_unit_cmp(l->size.block_size, l->pos) == 0;
  out->trims_breaks = b->trims_breaks;
  if (!l->floats.stopped) {
    out->has_shortage = b->has_shortage;
    out->shortage = b->shortage;
    out->cut_anywhere = b->cut_anywhere && !b->push;
    out->avoided = b->avoided && !b->push;
    out->few_widows = b->few_widows && !b->push;
  }
  if (b->push) {
    out->break_before = b->start_wish;
  }
  else {
    out->break_before.avoid = b->start_wish.avoid;
    if (!b->token && !l->contain_layout) {
      out->break_after = b->end_wish;
    }
  }
  if (!l->floats.stopped && b->push && b->passed) {
    /* (A box that moves says no more than that: how it may break is for one that knows what a break before it is worth.) */
    GLAY_Result r = glay_break_point_create(l->allocator, l->box, b->inner ? GLAY_BREAK_INSIDE_CHILD
        : l->data->flex ? GLAY_BREAK_BEFORE_ROW : l->column_flow ? GLAY_BREAK_BEFORE_CHILD : GLAY_BREAK_AFTER_LINES, b->best_index,
        b->inside ? worse_of(b->best_appeal, GLAY_BREAK_APPEAL_AVOIDED) : b->best_appeal, b->inner, &b->best, error);
    if (r != GLAY_OK) {
      return r;
    }
    out->best_break = b->best;
  }
  if (!l->floats.stopped && !b->push) {
    const GLAY_Unit high = l->size.block_size;
    out->break_appeal = b->took;
    out->tallest_unbreakable = glay_unit_max_of(glay_unit_max_of(b->tallest, glay_unit_zero()), b->inside ? high
        : glay_unit_max_of(glay__block_content_block_start(l), end_edges(l)));
    if (glay_unit_cmp(b->cloned.end, glay_unit_zero()) > 0 && glay_unit_cmp(b->tallest, glay_unit_zero()) > 0) {
      /* Balanced columns keep the repeated edges beside what is not divided, and do not truncate them (both browsers). */
      out->tallest_unbreakable = glay_unit_max_of(out->tallest_unbreakable,
          glay_unit_add(b->tallest, glay_unit_add(b->cloned.start, b->cloned.end, &l->clamped), &l->clamped));
    }
    if (b->uncut) {
      out->tallest_unbreakable = glay_unit_min_of(out->tallest_unbreakable, high); /* (what it clips needs no room) */
    }
    /* Nothing is gone back to in a grid that is whole: it moves instead, or an avoided break after it is taken (Chromium). */
    if (b->token ? b->back : b->passed && can_grow(l) && !glay__block_break_grid(l->box)) {
      GLAY_Result r = glay_break_point_create(l->allocator, l->box, b->inner ? GLAY_BREAK_INSIDE_CHILD
          : l->data->flex ? GLAY_BREAK_BEFORE_ROW : b->after_lines ? GLAY_BREAK_AFTER_LINES : GLAY_BREAK_BEFORE_CHILD,
          b->best_index, b->inside ? worse_of(b->best_appeal, GLAY_BREAK_APPEAL_AVOIDED) : b->best_appeal, b->inner, &b->best, error);
      if (r != GLAY_OK) {
        return r;
      }
      out->best_break = b->best;
    }
  }
  if (!b->exact && !b->from && !l->floats.stopped) {
    /* Its margins may start it lower than its space has it, by no more than theirs. (Also where this space has them in it: the
       answer may be used again in one that has not.) */
    GLAY_Unit needed = glay_unit_add(b->needed, b->cloned.end, &l->clamped);
    needed = l->independent ? needed : glay_unit_add(needed, out->start_margin_strut.positive, &l->clamped);
    if (glay_unit_cmp(needed, glay_unit_sub(space->fragmentainer.block_size, space->fragmentainer.block_offset, NULL)) <= 0) {
      glay_deps_room(deps, needed);
      if (b->reads_start) {
        glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER_START, glay_unit_zero());
      }
      return GLAY_OK;
    }
  }
  glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER, glay_unit_zero());
  glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER_START, glay_unit_zero());
  if (!placed) {
    l->floats.reads = true; /* where it starts */
  }
  return GLAY_OK;
}

/* ---- for a flex container (flex_break.c) ---- */

bool glay__block_break_divides(const BlockLocal * l, const GLAY_Box * box, const char ** feature, const char ** at_step) {
  *feature = NULL;
  *at_step = NULL;
  return kind_of(l, box) == BREAKS;
}

void glay__block_break_passed(BlockLocal * l, size_t row, GLAY_BreakAppeal appeal, GLAY_BreakPoint * inner) {
  l->brk.index = row;
  point_passed(&l->brk, appeal, inner);
}

void glay__block_break_took(const GLAY_ConstraintSpace * space, BlockLocal * l, GLAY_BreakAppeal appeal, bool forced, GLAY_BreakPoint * inner) {
  break_taken(space, l, appeal, forced, inner);
}

void glay__block_break_short(BlockLocal * l, GLAY_Unit more) {
  short_of(&l->brk, more);
}

bool glay__block_break_may_move(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  return may_move(space, l);
}

GLAY_Size glay__block_break_held(const GLAY_ConstraintSpace * space, BlockLocal * l) {
  return held(space, l);
}

GLAY_Unit glay__block_break_left(BlockLocal * l) {
  return glay_unit_sub(room(l), glay__block_content_block_start(l), &l->clamped);
}

GLAY_Result glay__block_break_beside(BlockLocal * l, const GLAY_BreakToken * token, GLAY_Error * error) {
  return beside_add(l, token, error);
}
