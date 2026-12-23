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
 * `mstack` and `mlongdiv` of MathML 4 (math_internal.h; design.md, section 20), over stack_internal.h and longdiv_internal.h. They are laid out so only where the caller asks
 * for it (::GLAY_MATH_EXTENSION_ELEMENTARY).
 *
 * The children of a stack are the cells of its rows, however deep in its parts they are: the stack has every one measured and laid
 * out as any math box has its children. What is here finds the rows they are in and the parts, and says where all of them go.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../math/dict_internal.h"
#include "../math/longdiv_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "math_items.h"

#define NONE SIZE_MAX

bool glay__math_part(const GLAY_Box * box) {
  const GLAY_BoxMath * math = glay__box_math(box);
  return math && math->element >= GLAY_MATH_ELEMENT_STACK_GROUP && math->element <= GLAY_MATH_ELEMENT_STACK_LINE;
}

/* `k`, a child of a stack or of one of its parts, or what is first in or after it and no part. */
static const GLAY_Box * past_parts(const GLAY_Box * box, const GLAY_Box * k) {
  const GLAY_Box * in = box;
  if (k) {
    in = glay_box_parent(k);
  }
  for (;;) {
    while (!k && in != box) {
      k = glay_box_next_sibling(in);
      in = glay_box_parent(in);
    }
    if (!k || !glay__math_part(k)) {
      return k;
    }
    in = k;
    k = glay_box_first_child(k);
  }
}

const GLAY_Box * glay__math_kid_first(const GLAY_Box * box) {
  return past_parts(box, glay_box_first_child(box));
}

const GLAY_Box * glay__math_kid_next(const GLAY_Box * box, const GLAY_Box * kid) {
  const GLAY_Box * next = glay_box_next_sibling(kid);
  const GLAY_Box * in = glay_box_parent(kid);
  while (!next && in != box) {
    next = glay_box_next_sibling(in);
    in = glay_box_parent(in);
  }
  return next ? past_parts(box, next) : NULL;
}

void glay__math_stack_parts_free(const GLAY_Allocator * a, GLAY_MathStackParts * parts) {
  if (parts) {
    for (size_t i = 0; parts->parts && i < parts->count; i++) {
      glay_fragment_builder_discard(parts->parts[i].builder);
      glay__oof_free(a, &parts->parts[i].oof);
    }
    a->free_fn(a->ctx, parts->parts);
    a->free_fn(a->ctx, parts->oof_part);
    a->free_fn(a->ctx, parts->items);
    a->free_fn(a->ctx, parts->item_part);
    a->free_fn(a->ctx, parts);
  }
}

/* What the attributes and the place of a part say of what is in it. */
typedef struct Part {
  int32_t position, shift; /* a group's */
  size_t children;         /* a group's rows and groups so far */
  size_t row;              /* the row it is, or is in */
  GLAY_MathCarryPlace at;  /* of carries */
  GLAY_MathNotations crossout;
  /* The edges of what is in it, from the stack's line-left and line-over ones: nothing yet where `any` is false. */
  bool any;
  GLAY_Unit left, right, top, bottom;
} Part;

typedef struct Stack {
  GLAY_MathArrangement * m;
  GLAY_MathStackParts * out;
  Part * parts; /* by `out->parts` */
  GLAY_MathStackRow * rows;
  size_t * row_part; /* the part that is the row or the innermost that holds it */
  size_t row_count;
  GLAY_MathStackCell * cells; /* by the stack's children */
  GLAY_MathNotations * crossouts;
  size_t cell_count;
  GLAY_Unit * widths, * x; /* one allocation */
  int64_t from, to;
  const char * point; /* the character that is the decimal point */
  size_t point_length;
  bool pointed;       /* it was found in the row being filled */
  size_t number_end;  /* the cells to the end of the first number in that row, or NONE */
  GLAY_MathFont font;
  GLAY_MathConstants constants;
  GLAY_MathStackSpaces spaces;
  GLAY_MathGlyph zero;
  GLAY_Unit width, height, baseline;
  bool rtl;
  /* Of an `mlongdiv`: what is around the stack, whose line-left edge is `division.x` from that of the whole, `division.whole` wide. */
  bool divides, division_over; /* and that the result is a row */
  GLAY_MathDivision division;
  size_t divisor, result; /* the children that are no cells of a row; NONE for none */
  size_t own_line;        /* the row that is the rule over the dividend; NONE */
  size_t dividend;        /* the first of the rows after the result */
  GLAY_MathConstruction signs[3]; /* the third where the first, U+27CC, does not reach */
  GLAY_MathStretched drawn[2];
  bool draws[2];
} Stack;

static GLAY_Result out_of_memory(GLAY_Error * error) {
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory laying a stack of elementary math out", NULL);
  return GLAY_ERR_OOM;
}

static GLAY_Result attribute(const Stack * st, const GLAY_Box * box, const char * name, const char ** value, size_t * length,
    GLAY_Error * error) {
  const GLAY_StyledTree * tree = st->m->inl->tree;
  *value = NULL;
  *length = 0;
  return glay_box_anonymous(box) || !glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_ATTRIBUTE)
      ? GLAY_OK
      : tree->math_attribute(tree->user, glay_box_node(box), name, value, length, error);
}

/* The "0" of a font; zeroed where it has none. */
static GLAY_Result zero_of(const GLAY_MathFont * font, GLAY_MathGlyph * out, bool * clamped, GLAY_Error * error) {
  uint32_t glyph;
  bool found;
  GLAY_Result r = glay__math_glyph_for_char(font, 0x30, false, &found, &glyph, error);
  memset(out, 0, sizeof *out);
  return r != GLAY_OK || !found ? r : glay__math_glyph_read(font, glyph, &found, out, clamped, error);
}

static GLAY_Result integer_of(const Stack * st, const GLAY_Box * box, const char * name, int32_t * out, GLAY_Error * error) {
  const char * value;
  size_t length;
  const GLAY_Result r = attribute(st, box, name, &value, &length, error);
  *out = r == GLAY_OK && value ? glay__math_stack_integer(value, length) : 0;
  return r;
}

static GLAY_Result length_of(const Stack * st, const GLAY_Box * box, const char * name, bool * given, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_StyledTree * tree = st->m->inl->tree;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  GLAY_Unit value = glay_unit_zero();
  GLAY_Result r = GLAY_OK;
  if (glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_LENGTH) &&
      (r = tree->math_length(tree->user, glay_box_node(box), name, (const GMARK_CSS_Computed_Style *)glay_box_style(box), NULL, &kind, &value,
           st->m->clamped, error)) != GLAY_OK) {
    return r;
  }
  *given = kind == GLAY_LENGTH_RESOLVED;
  *out = value;
  return GLAY_OK;
}

/* ---- the rows ---- */

/* The decimal point's column, once every cell of the last row is known. */
static void row_done(Stack * st) {
  if (st->row_count) {
    GLAY_MathStackRow * r = &st->rows[st->row_count - 1];
    if (r->kind != GLAY_MATH_STACK_LINE && !st->pointed) {
      r->point = st->number_end != NONE ? st->number_end : r->count;
    }
  }
}

static GLAY_MathStackRow * row_begin(Stack * st, GLAY_MathStackRowKind kind, int32_t position, size_t part) {
  GLAY_MathStackRow * r = &st->rows[st->row_count];
  row_done(st);
  memset(r, 0, sizeof *r);
  r->kind = kind;
  r->position = position;
  r->first = st->cell_count;
  st->row_part[st->row_count++] = part;
  st->pointed = false;
  st->number_end = NONE;
  if (kind != GLAY_MATH_STACK_LINE) {
    r->over = st->zero.ascent;
    r->under = st->zero.descent;
  }
  return r;
}

/* The next child's position in the group `part`. */
static int32_t next_position(Stack * st, size_t part, int32_t own) {
  Part * g = part == NONE ? NULL : &st->parts[part];
  return g ? glay__math_stack_position(g->position, g->shift, g->children++, own) : glay__math_stack_position(0, 0, 0, own);
}

static bool is_empty(const GLAY_Box * box) {
  for (;;) {
    const GLAY_BoxMath * math = glay__box_math(box);
    const GLAY_Box * in = glay__inflow_first(box);
    if (!math || math->element != GLAY_MATH_ELEMENT_ROW) {
      return false;
    }
    if (!in) {
      return true;
    }
    if (!glay_box_anonymous(box) || glay__inflow_next(in)) {
      return false;
    }
    box = in; /* the content of an `mscarry` */
  }
}

static bool is_point(const Stack * st, const GLAY_Box * box) {
  const GLAY_BoxMath * math = glay__box_math(box);
  const GLAY_Box * text = glay_box_first_child(box);
  size_t n = 0;
  const char * s;
  if (!math || (math->element != GLAY_MATH_ELEMENT_TOKEN && math->element != GLAY_MATH_ELEMENT_OPERATOR) || !text ||
      glay_box_next_sibling(text) || !glay__inline_text(st->m->inl, text) || !(s = glay_box_text(text, &n))) {
    return false;
  }
  return n == st->point_length && memcmp(s, st->point, n) == 0;
}

static void cell_add(Stack * st, size_t kid, size_t part) {
  GLAY_MathKid * k = &st->m->kids[kid];
  GLAY_MathStackCell * c = &st->cells[kid];
  GLAY_MathStackRow * r = &st->rows[st->row_count - 1];
  const Part * in = part == NONE ? NULL : &st->parts[part];
  k->part = part;
  c->width = k->metrics.inline_size;
  c->over = glay_unit_max_of(k->metrics.ascent, k->metrics.ink_ascent);
  c->under = glay_unit_max_of(k->metrics.descent, k->metrics.ink_descent);
  c->empty = is_empty(k->box) && glay_unit_to_raw(c->width) == 0;
  c->at = r->kind == GLAY_MATH_STACK_CARRIES ? in->at : GLAY_MATH_CARRY_N;
  st->crossouts[kid] = r->kind == GLAY_MATH_STACK_CARRIES ? in->crossout : 0;
  if (!st->pointed && r->kind == GLAY_MATH_STACK_ROW && is_point(st, k->box)) {
    st->pointed = true;
    r->point = r->count;
  }
  r->count++;
  st->cell_count++;
}

/* "thin", "medium" and "thick": MathML 4 leaves the first and the last to the renderer. */
static GLAY_Result line_read(Stack * st, const GLAY_Box * box, GLAY_MathStackRow * r, GLAY_Error * error) {
  const GLAY_Unit medium = glay_unit_max_of(st->constants.fraction_rule_thickness, glay_unit_zero());
  const char * value;
  size_t length;
  int32_t columns;
  bool given;
  GLAY_Result x;
  if ((x = integer_of(st, box, "length", &columns, error)) != GLAY_OK || (x = length_of(st, box, "leftoverhang", &given, &r->left, error)) != GLAY_OK ||
      (x = length_of(st, box, "rightoverhang", &given, &r->right, error)) != GLAY_OK ||
      (x = length_of(st, box, "mslinethickness", &given, &r->under, error)) != GLAY_OK ||
      (x = attribute(st, box, "mslinethickness", &value, &length, error)) != GLAY_OK) {
    return x;
  }
  r->count = columns > 0 ? (size_t)columns : 0;
  if (!given) {
    const int weight = value ? glay__math_line_weight(value, length) : 0;
    r->under = weight < 0 ? glay_unit_mul_div(medium, 1, 2, GLAY_ROUND_NEAREST, st->m->clamped)
        : weight > 0      ? glay_unit_add(medium, medium, st->m->clamped)
                          : medium;
  }
  r->under = glay_unit_max_of(r->under, glay_unit_zero());
  return GLAY_OK;
}

static GLAY_Result carry_read(Stack * st, const GLAY_Box * box, Part * p, GLAY_Error * error) {
  const char * value;
  size_t length;
  GLAY_Result r;
  if ((r = attribute(st, box, "location", &value, &length, error)) != GLAY_OK) {
    return r;
  }
  if (value) {
    (void)glay__math_carry_place(value, length, &p->at);
  }
  if ((r = attribute(st, box, "crossout", &value, &length, error)) == GLAY_OK && value) {
    p->crossout = glay__math_crossout(value, length);
  }
  return r;
}

/* The part `box`, in the part `in`, whose element is `element`: with its row, where it is one or begins one. */
static GLAY_Result part_begin(Stack * st, const GLAY_Box * box, GLAY_MathElement element, size_t in, bool rows, size_t kid, GLAY_Error * error) {
  const size_t at = st->out->count++;
  GLAY_MathStackPart * o = &st->out->parts[at];
  Part * p = &st->parts[at];
  int32_t own = 0;
  GLAY_Result r = GLAY_OK;
  o->box = box;
  o->parent = in;
  o->first_kid = kid;
  if (rows && element != GLAY_MATH_ELEMENT_STACK_STYLE && element != GLAY_MATH_ELEMENT_STACK_NUMBER &&
      (r = integer_of(st, box, "position", &own, error)) != GLAY_OK) {
    return r;
  }
  if (rows) {
    p->position = next_position(st, in, own);
  }
  switch (element) {
  case GLAY_MATH_ELEMENT_STACK_GROUP: return integer_of(st, box, "shift", &p->shift, error);
  case GLAY_MATH_ELEMENT_STACK_LINE: return line_read(st, box, row_begin(st, GLAY_MATH_STACK_LINE, p->position, at), error);
  case GLAY_MATH_ELEMENT_STACK_CARRIES: {
    GLAY_MathStackRow * row = row_begin(st, GLAY_MATH_STACK_CARRIES, p->position, at);
    GLAY_MathFont font;
    GLAY_MathGlyph zero;
    /* What a row of them that draws nothing has under another: a "0" of theirs. */
    if ((r = glay__math_font_of(st->m->inl, (const GMARK_CSS_Computed_Style *)glay_box_style(box), st->m->store, &font, st->m->clamped,
             error)) != GLAY_OK ||
        (r = zero_of(&font, &zero, st->m->clamped, error)) != GLAY_OK) {
      return r;
    }
    row->over = zero.ascent;
    row->under = zero.descent;
    return carry_read(st, box, p, error);
  }
  case GLAY_MATH_ELEMENT_STACK_CARRY:
    p->at = st->parts[in].at;
    p->crossout = st->parts[in].crossout;
    return carry_read(st, box, p, error);
  default:
    if (rows) {
      (void)row_begin(st, GLAY_MATH_STACK_ROW, p->position, element == GLAY_MATH_ELEMENT_STACK_ROW ? at : in);
    }
    return GLAY_OK;
  }
}

/* A child that is in no row. */
static void free_add(Stack * st, size_t kid) {
  const GLAY_MathKid * k = &st->m->kids[kid];
  GLAY_MathStackCell * c = &st->cells[kid];
  st->m->kids[kid].part = NONE;
  c->width = k->metrics.inline_size;
  c->over = glay_unit_max_of(k->metrics.ascent, k->metrics.ink_ascent);
  c->under = glay_unit_max_of(k->metrics.descent, k->metrics.ink_descent);
  st->cell_count++;
}

/* What is before the dividend is found: the rule over it, where there is one, and then its rows. */
static void dividend_begin(Stack * st) {
  if (st->divides && st->dividend == NONE) {
    if (st->division_over) {
      st->own_line = st->row_count;
      row_begin(st, GLAY_MATH_STACK_LINE, 0, NONE)->under = glay_unit_max_of(st->constants.fraction_rule_thickness, glay_unit_zero());
    }
    st->dividend = st->row_count;
  }
}

/* The rows and the parts, in the order of the tree: the children of the stack are met in theirs. */
static GLAY_Result rows_find(Stack * st, GLAY_Error * error) {
  const GLAY_Box * const top = st->m->box;
  const GLAY_Box * b = glay_box_first_child(top);
  size_t in = NONE, kid = 0, met = 0;
  GLAY_Result r;
  for (;;) {
    while (!b) {
      if (in == NONE) {
        dividend_begin(st);
        row_done(st);
        return GLAY_OK;
      }
      const GLAY_MathStackPart * left = &st->out->parts[in];
      if (glay__box_math(left->box)->element == GLAY_MATH_ELEMENT_STACK_NUMBER && st->number_end == NONE && kid > left->first_kid) {
        st->number_end = st->rows[st->row_count - 1].count;
      }
      b = glay_box_next_sibling(left->box);
      in = left->parent;
    }
    if (glay__box_out_of_flow(b)) {
      st->out->oof_part[st->out->oof_count++] = in;
      b = glay_box_next_sibling(b);
      continue;
    }
    if (in == NONE && st->divides && met < 2) {
      const bool divisor = !met++;
      const bool empty = !glay__math_part(b) && is_empty(b);
      if (divisor ? !glay__math_part(b) : (!st->division_over || empty)) {
        *(divisor ? &st->divisor : &st->result) = kid;
        free_add(st, kid++);
        b = glay_box_next_sibling(b);
        continue;
      }
    }
    else if (in == NONE) {
      dividend_begin(st);
    }
    const bool rows = in == NONE || glay__box_math(st->out->parts[in].box)->element == GLAY_MATH_ELEMENT_STACK_GROUP;
    if (glay__math_part(b)) {
      const size_t at = st->out->count;
      if ((r = part_begin(st, b, glay__box_math(b)->element, in, rows, kid, error)) != GLAY_OK) {
        return r;
      }
      in = at;
      b = glay_box_first_child(b);
      continue;
    }
    if (rows) {
      (void)row_begin(st, GLAY_MATH_STACK_ROW, next_position(st, in, 0), in);
    }
    cell_add(st, kid++, in);
    b = glay_box_next_sibling(b);
  }
}

/* ---- what the stack reads ---- */

static GLAY_Result point_read(Stack * st, GLAY_Error * error) {
  const GLAY_Box * from = glay__box_math(st->m->box)->decimal_point;
  const char * value = NULL;
  size_t length = 0;
  const GLAY_Result r = from ? attribute(st, from, "decimalpoint", &value, &length, error) : GLAY_OK;
  st->point = value ? value : ".";
  st->point_length = value ? length : 1;
  return r;
}

static GLAY_Result stack_read(Stack * st, GLAY_MathStackAlign * align, GLAY_MathStackBaseline * baseline, GLAY_Error * error) {
  GLAY_MathArrangement * m = st->m;
  const GLAY_MathConstants * c = &st->constants;
  const bool compact = glay__math_style_compact(m->props, m->style);
  GLAY_MathStackSpaces * s = &st->spaces;
  const char * value;
  size_t length;
  GLAY_Result r;
  if ((r = glay__math_read_font(m, &st->font, &st->constants, error)) != GLAY_OK ||
      (r = zero_of(&st->font, &st->zero, m->clamped, error)) != GLAY_OK || (r = point_read(st, error)) != GLAY_OK) {
    return r;
  }
  st->rtl = gmark_css_computed_flow(m->style).direction == GMARK_CSS_DIRECTION_RTL;
  s->zero = glay_unit_max_of(st->zero.advance, glay_unit_zero());
  s->row = compact ? c->stack_gap_min : c->stack_display_style_gap_min;
  s->line_over = compact ? c->fraction_numerator_gap_min : c->fraction_num_display_style_gap_min;
  s->line_under = compact ? c->fraction_denominator_gap_min : c->fraction_denom_display_style_gap_min;
  s->carry_over = c->upper_limit_gap_min;
  s->carry_under = c->lower_limit_gap_min;
  s->raise = c->superscript_shift_up;
  s->lower = c->subscript_shift_down;
  if ((r = attribute(st, m->box, "charspacing", &value, &length, error)) != GLAY_OK) {
    return r;
  }
  const int spacing = value ? glay__math_stack_spacing(value, length) : GLAY_MATH_STACK_SPACING_MEDIUM;
  s->column = glay__math_px(st->font.em_px * (spacing < 0 ? GLAY_MATH_STACK_SPACING_MEDIUM : spacing) / 18, m->clamped);
  if (spacing < 0) {
    GLAY_Unit asked;
    if ((r = length_of(st, m->box, "charspacing", &s->fixed, &asked, error)) != GLAY_OK) {
      return r;
    }
    s->column = s->fixed ? asked : s->column;
  }
  s->column = glay_unit_max_of(s->column, glay_unit_zero());
  if ((r = attribute(st, m->box, "charalign", &value, &length, error)) != GLAY_OK) {
    return r;
  }
  if (value) {
    (void)glay__math_stack_side(value, length, &s->side);
  }
  if ((r = attribute(st, m->box, "longdivstyle", &value, &length, error)) != GLAY_OK) {
    return r;
  }
  st->division.style = glay__math_division_style(value ? value : "", length);
  *align = GLAY_MATH_STACK_ALIGN_DECIMALPOINT;
  if ((r = attribute(st, m->box, "stackalign", &value, &length, error)) != GLAY_OK) {
    return r;
  }
  if (value) {
    (void)glay__math_stack_align(value, length, align);
  }
  if ((r = attribute(st, m->box, "align", &value, &length, error)) != GLAY_OK) {
    return r;
  }
  *baseline = glay__math_stack_baseline(value ? value : "", length);
  return GLAY_OK;
}

/* ---- where it all goes ---- */

/* `left` is from the line-left edge of the stack. */
static GLAY_LogicalRect rect_of(const Stack * st, GLAY_Unit left, GLAY_Unit top, GLAY_Unit width, GLAY_Unit height) {
  bool * clamped = st->m->clamped;
  return glay__math_rect(st->m, glay__math_from_left(st->division.whole, glay_unit_add(st->division.x, left, clamped), width, st->rtl, clamped), glay_unit_sub(st->baseline, top, clamped),
      width, height);
}

static void hold(Part * p, GLAY_Unit left, GLAY_Unit right, GLAY_Unit top, GLAY_Unit bottom) {
  p->left = p->any ? glay_unit_min_of(p->left, left) : left;
  p->right = p->any ? glay_unit_max_of(p->right, right) : right;
  p->top = p->any ? glay_unit_min_of(p->top, top) : top;
  p->bottom = p->any ? glay_unit_max_of(p->bottom, bottom) : bottom;
  p->any = true;
}

/* The rectangles of the parts: a row, a group and a row of carries are as wide as the stack, as a table's row is as the table, and
   what is in a row as its cells. */
static void parts_place(Stack * st) {
  bool * clamped = st->m->clamped;
  const GLAY_Unit zero = glay_unit_zero();
  for (size_t i = 0; i < st->row_count; i++) {
    const GLAY_MathStackRow * r = &st->rows[i];
    if (i == st->own_line) {
      continue;
    }
    if (r->kind == GLAY_MATH_STACK_LINE) {
      GLAY_Unit x, w;
      Part * p = &st->parts[st->row_part[i]];
      glay__math_stack_line(r, st->from, st->widths, st->x, st->width, &x, &w, clamped);
      hold(p, x, glay_unit_add(x, w, clamped), r->top, r->bottom);
      continue;
    }
    if (st->row_part[i] != NONE) {
      hold(&st->parts[st->row_part[i]], zero, st->width, r->top, r->bottom);
    }
    for (size_t k = r->first; k < r->first + r->count; k++) {
      const GLAY_MathStackCell * c = &st->cells[k];
      const bool carry = r->kind == GLAY_MATH_STACK_CARRIES;
      if (st->m->kids[k].part != NONE) {
        hold(&st->parts[st->m->kids[k].part], c->x, glay_unit_add(c->x, c->width, clamped), carry ? glay_unit_sub(c->y, c->over, clamped) : r->top,
            carry ? glay_unit_add(c->y, c->under, clamped) : r->bottom);
      }
    }
  }
  for (size_t i = st->out->count; i--;) {
    GLAY_MathStackPart * o = &st->out->parts[i];
    const Part * p = &st->parts[i];
    const GLAY_MathElement e = glay__box_math(o->box)->element;
    const bool wide = e == GLAY_MATH_ELEMENT_STACK_GROUP || e == GLAY_MATH_ELEMENT_STACK_ROW || e == GLAY_MATH_ELEMENT_STACK_CARRIES;
    const GLAY_Unit left = wide ? zero : p->left, right = wide ? st->width : p->right;
    if (p->any && o->parent != NONE) {
      hold(&st->parts[o->parent], p->left, p->right, p->top, p->bottom);
    }
    o->rect = rect_of(st, left, p->top, glay_unit_sub(right, left, clamped), glay_unit_sub(p->bottom, p->top, clamped));
  }
}

static GLAY_LogicalOffset within(const Stack * st, GLAY_LogicalOffset at, size_t part) {
  const GLAY_LogicalOffset in = st->out->parts[part].rect.offset;
  at.inline_offset = glay_unit_sub(at.inline_offset, in.inline_offset, st->m->clamped);
  at.block_offset = glay_unit_sub(at.block_offset, in.block_offset, st->m->clamped);
  return at;
}

static GLAY_MathItem * item_add(Stack * st, size_t part, GLAY_MathItemKind kind) {
  GLAY_MathItem * it = &st->out->items[st->out->item_count];
  st->out->item_part[st->out->item_count++] = part;
  memset(it, 0, sizeof *it);
  it->kind = kind;
  return it;
}

/* The strikes of carry `kid` over the cell under it, in its own part or that of its row. */
static void crossout_draw(Stack * st, size_t kid, const GLAY_MathStackCell * under) {
  bool * clamped = st->m->clamped;
  const size_t part = st->m->kids[kid].part;
  GLAY_MathStroke strokes[GLAY_MATH_MAX_STROKES];
  GLAY_MathEnclosing e;
  GLAY_MathRoom room;
  size_t n;
  memset(&e, 0, sizeof e);
  e.inline_size = under->width;
  e.ascent = under->over;
  e.descent = under->under;
  e.thickness = glay_unit_max_of(st->constants.fraction_rule_thickness, glay_unit_zero());
  n = glay__math_enclosure(&e, st->crossouts[kid], strokes, &room, clamped);
  for (size_t i = 0; i < n; i++) {
    const GLAY_MathStroke * s = &strokes[i];
    const GLAY_Unit x = glay_unit_add(under->x, s->x, clamped), y = glay_unit_sub(under->y, s->rise, clamped);
    if (s->kind == GLAY_MATH_STROKE_LINE) {
      GLAY_MathItem * it = item_add(st, part, GLAY_MATH_ITEM_LINE);
      it->thickness = e.thickness;
      it->from = within(st, rect_of(st, x, y, glay_unit_zero(), glay_unit_zero()).offset, part);
      it->to = within(st, rect_of(st, glay_unit_add(under->x, s->x1, clamped), glay_unit_sub(under->y, s->rise1, clamped), glay_unit_zero(),
                              glay_unit_zero()).offset, part);
    }
    else if (glay_unit_cmp(s->inline_size, glay_unit_zero()) > 0 && glay_unit_cmp(s->block_size, glay_unit_zero()) > 0) {
      GLAY_MathItem * it = item_add(st, part, GLAY_MATH_ITEM_BAR);
      it->upright = s->upright;
      it->rect = rect_of(st, x, y, s->inline_size, s->block_size);
      it->rect.offset = within(st, it->rect.offset, part);
    }
  }
}

static void draw(Stack * st) {
  for (size_t i = 0; i < st->row_count; i++) {
    const GLAY_MathStackRow * r = &st->rows[i];
    if (i == st->own_line) {
      continue; /* (division_draw()) */
    }
    if (r->kind == GLAY_MATH_STACK_LINE) {
      const GLAY_LogicalRect at = st->out->parts[st->row_part[i]].rect;
      if (glay_unit_cmp(at.size.inline_size, glay_unit_zero()) > 0 && glay_unit_cmp(at.size.block_size, glay_unit_zero()) > 0) {
        item_add(st, st->row_part[i], GLAY_MATH_ITEM_BAR)->rect.size = at.size;
      }
    }
    for (size_t k = 0; r->kind == GLAY_MATH_STACK_CARRIES && r->target != NONE && k < r->count; k++) {
      const size_t under = glay__math_stack_cell_at(&st->rows[r->target], r->column + (int64_t)k);
      if (st->crossouts[r->first + k] && under != NONE && !st->cells[under].empty) {
        crossout_draw(st, r->first + k, &st->cells[under]);
      }
    }
  }
}

/* ---- long division ---- */

/* The signs of the style. In a measure only the widest forms are known; of that which is as high as the dividend a layout has the one
   that is. */
static GLAY_Result signs_find(Stack * st, GLAY_Error * error) {
  GLAY_MathArrangement * m = st->m;
  GLAY_MathDivision * d = &st->division;
  uint32_t c[2];
  GLAY_Result r;
  glay__math_division_signs(d->style, c);
  for (size_t i = 0; i < 2 && c[i]; i++) {
    const char text = (char)c[i];
    GLAY_MathDivisionPiece * p = &d->signs[i];
    if ((r = glay__math_sign_read(m, &st->font, c[i], false, &st->signs[i], error)) != GLAY_OK) {
      return r;
    }
    if (c[i] < 0x80) {
      const GLAY_MathForm form = text == ')' ? GLAY_MATH_FORM_POSTFIX : text == '(' ? GLAY_MATH_FORM_PREFIX : GLAY_MATH_FORM_INFIX;
      const GLAY_MathOperatorValues v = glay__math_operator_values_of(&text, 1, form, false);
      p->before = glay__math_px(st->font.em_px * v.lspace / GLAY_MATH_SPACE_PER_EM, m->clamped);
      p->after = glay__math_px(st->font.em_px * v.rspace / GLAY_MATH_SPACE_PER_EM, m->clamped);
      st->draws[i] = glay__math_unstretched(&st->signs[i], glay_unit_zero(), &st->drawn[i]);
      continue;
    }
    if ((r = glay__math_sign_read(m, &st->font, ')', false, &st->signs[2], error)) != GLAY_OK) {
      return r;
    }
    if (m->pass != GLAY_MATH_PASS_LAYOUT) {
      p->width = glay_unit_max_of(st->signs[0].preferred_inline_size, st->signs[2].preferred_inline_size);
      return GLAY_OK;
    }
    if ((r = glay__math_division_sign(&st->signs[0], &st->signs[2], glay_unit_sub(d->bottom, d->rule, m->clamped), &st->draws[0], &st->drawn[0],
             m->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t i = 0; i < 2; i++) {
    if (st->draws[i]) {
      d->signs[i].width = st->drawn[i].width;
      d->signs[i].over = st->drawn[i].ascent;
      d->signs[i].under = st->drawn[i].descent;
    }
  }
  return GLAY_OK;
}

static void piece_of(const Stack * st, size_t kid, GLAY_MathDivisionPiece * out) {
  if (kid != NONE) {
    out->width = st->cells[kid].width;
    out->over = st->cells[kid].over;
    out->under = st->cells[kid].under;
  }
}

static void piece_put(Stack * st, size_t kid, const GLAY_MathDivisionPiece * p) {
  if (kid != NONE) {
    st->cells[kid].x = glay_unit_sub(p->x, st->division.x, st->m->clamped); /* (from the stack, as a cell's) */
    st->cells[kid].y = p->y;
  }
}

/* Around the stack, whose rows are placed. */
static GLAY_Result divide(Stack * st, GLAY_Error * error) {
  GLAY_MathDivision * d = &st->division;
  size_t i = st->dividend;
  GLAY_Result r;
  d->width = st->width;
  d->height = st->height;
  d->rule = st->own_line == NONE ? glay_unit_zero() : st->rows[st->own_line].top;
  d->top = d->baseline = d->bottom = st->height; /* without a dividend */
  while (i < st->row_count && st->rows[i].kind == GLAY_MATH_STACK_CARRIES && st->rows[i].target != NONE) {
    i = st->rows[i].target;
  }
  if (i < st->row_count) {
    d->top = st->rows[i].top;
    d->bottom = st->rows[i].bottom;
    d->baseline = st->rows[i].baseline;
  }
  d->thickness = glay_unit_max_of(st->constants.fraction_rule_thickness, glay_unit_zero());
  d->pad = glay__math_px(0.4 * st->font.em_px, st->m->clamped);
  d->gap_over = st->spaces.line_over;
  d->gap_under = st->spaces.line_under;
  piece_of(st, st->divisor, &d->divisor);
  piece_of(st, st->result, &d->result);
  if ((r = signs_find(st, error)) != GLAY_OK) {
    return r;
  }
  glay__math_division_place(d, st->m->clamped);
  piece_put(st, st->divisor, &d->divisor);
  piece_put(st, st->result, &d->result);
  return GLAY_OK;
}

/* The rules and the signs, which are the element's own. */
static GLAY_Result division_draw(Stack * st, GLAY_Error * error) {
  const GLAY_MathDivision * d = &st->division;
  bool * clamped = st->m->clamped;
  GLAY_MathItem items[GLAY_MATH_DIVISION_BARS + 2];
  size_t n = 0;
  memset(items, 0, sizeof items);
  for (size_t i = 0; i < 2; i++) {
    if (st->draws[i]) {
      const GLAY_MathDivisionPiece * p = &d->signs[i];
      const GLAY_LogicalRect at = rect_of(st, glay_unit_sub(p->x, d->x, clamped), glay_unit_sub(p->y, p->over, clamped), p->width,
          glay_unit_add(p->over, p->under, clamped));
      items[n++] = glay__math_item_glyphs(&st->font, &st->drawn[i], &at);
    }
  }
  for (size_t i = 0; i < d->bar_count; i++) {
    const GLAY_MathDivisionBar * b = &d->bars[i];
    items[n].kind = GLAY_MATH_ITEM_BAR;
    items[n].upright = b->upright;
    items[n++].rect = rect_of(st, glay_unit_sub(b->x, d->x, clamped), b->y, b->width, b->height);
  }
  return glay__math_draw(st->m, items, n, error);
}

static GLAY_Result make_room(Stack * st, GLAY_Error * error) {
  const GLAY_Allocator * a = st->m->allocator;
  const GLAY_Box * const top = st->m->box;
  size_t parts = 0, others = 0;
  const size_t cells = st->m->count;
  for (const GLAY_Box * b = glay_box_first_child(top); b;) {
    const bool part = glay__math_part(b) && !glay__box_out_of_flow(b);
    const GLAY_Box * next = part ? glay_box_first_child(b) : NULL;
    parts += part;
    others += glay__box_out_of_flow(b) != GLAY_IN_FLOW;
    while (!next && b != top) {
      next = glay_box_next_sibling(b);
      b = glay_box_parent(b);
    }
    b = next;
  }
  /* (A box is much larger than anything here, so no product is past what memory holds.) */
  st->out = (GLAY_MathStackParts *)a->calloc_fn(a->ctx, 1, sizeof *st->out);
  st->parts = (Part *)a->calloc_fn(a->ctx, parts + 1, sizeof *st->parts);
  st->rows = (GLAY_MathStackRow *)a->calloc_fn(a->ctx, parts + cells + 2, sizeof *st->rows);
  st->row_part = (size_t *)a->calloc_fn(a->ctx, parts + cells + 2, sizeof *st->row_part);
  st->cells = (GLAY_MathStackCell *)a->calloc_fn(a->ctx, cells + 1, sizeof *st->cells);
  st->crossouts = (GLAY_MathNotations *)a->calloc_fn(a->ctx, cells + 1, sizeof *st->crossouts);
  if (!st->out || !st->parts || !st->rows || !st->row_part || !st->cells || !st->crossouts ||
      !(st->out->parts = (GLAY_MathStackPart *)a->calloc_fn(a->ctx, parts + 1, sizeof *st->out->parts)) ||
      !(st->out->oof_part = (size_t *)a->calloc_fn(a->ctx, others + 1, sizeof *st->out->oof_part))) {
    return out_of_memory(error);
  }
  return GLAY_OK;
}

static GLAY_Result arrange(Stack * st, GLAY_Error * error) {
  GLAY_MathArrangement * m = st->m;
  const GLAY_Allocator * a = m->allocator;
  GLAY_MathStackAlign align;
  GLAY_MathStackBaseline baseline;
  GLAY_Result r;
  if ((r = make_room(st, error)) != GLAY_OK || (r = stack_read(st, &align, &baseline, error)) != GLAY_OK ||
      (r = rows_find(st, error)) != GLAY_OK) {
    return r;
  }
  glay__math_stack_columns(align, st->rows, st->row_count, &st->from, &st->to);
  const size_t columns = (size_t)(st->to - st->from);
  if (!(st->widths = (GLAY_Unit *)a->calloc_fn(a->ctx, columns + 1, 2 * sizeof *st->widths))) {
    return out_of_memory(error);
  }
  st->x = st->widths + columns;
  glay__math_stack_place(&st->spaces, st->rows, st->row_count, st->cells, st->from, st->to, st->widths, st->x, &st->width, &st->height, m->clamped);
  st->division.whole = st->width;
  st->division.to = st->height;
  if (st->divides && (r = divide(st, error)) != GLAY_OK) {
    return r;
  }
  m->content.inline_size = st->division.whole;
  if (m->pass != GLAY_MATH_PASS_LAYOUT) {
    return GLAY_OK;
  }
  st->baseline = glay__math_stack_baseline_of(baseline, st->rows, st->row_count, st->own_line, st->height, st->constants.axis_height, m->clamped);
  m->content.ascent = m->content.ink_ascent = glay_unit_sub(st->baseline, st->division.from, m->clamped);
  m->content.descent = m->content.ink_descent = glay_unit_sub(st->division.to, st->baseline, m->clamped);
  for (size_t i = 0; i < m->count; i++) {
    m->kids[i].place.inline_offset = glay__math_from_left(st->division.whole, glay_unit_add(st->division.x, st->cells[i].x, m->clamped),
        st->cells[i].width, st->rtl, m->clamped);
    m->kids[i].place.rise = glay_unit_sub(st->baseline, st->cells[i].y, m->clamped);
  }
  if (!m->builder) {
    return GLAY_OK;
  }
  {
    size_t most = st->out->count;
    for (size_t i = 0; i < m->count; i++) {
      most += st->crossouts[i] ? 4 : 0;
    }
    st->out->items = (GLAY_MathItem *)a->calloc_fn(a->ctx, most + 1, sizeof *st->out->items);
    st->out->item_part = (size_t *)a->calloc_fn(a->ctx, most + 1, sizeof *st->out->item_part);
    if (!st->out->items || !st->out->item_part) {
      return out_of_memory(error);
    }
  }
  parts_place(st);
  draw(st);
  if (st->divides && (r = division_draw(st, error)) != GLAY_OK) {
    return r;
  }
  glay__math_stack_parts_free(a, *m->parts);
  *m->parts = st->out;
  st->out = NULL;
  return GLAY_OK;
}

GLAY_Result glay__math_arrange_stack(GLAY_MathArrangement * m, GLAY_Error * error) {
  const GLAY_Allocator * a = m->allocator;
  Stack st;
  GLAY_Result r;
  memset(&st, 0, sizeof st);
  st.m = m;
  st.divisor = st.result = st.own_line = st.dividend = NONE;
  st.divides = glay__box_math(m->box)->element == GLAY_MATH_ELEMENT_LONG_DIVISION;
  st.division_over = glay__box_math(m->box)->result_over;
  r = arrange(&st, error);
  for (size_t i = 0; i < 3; i++) {
    glay__math_construction_free(&st.signs[i]);
  }
  glay__math_stack_parts_free(a, st.out);
  a->free_fn(a->ctx, st.parts);
  a->free_fn(a->ctx, st.rows);
  a->free_fn(a->ctx, st.row_part);
  a->free_fn(a->ctx, st.cells);
  a->free_fn(a->ctx, st.crossouts);
  a->free_fn(a->ctx, st.widths);
  return r;
}
