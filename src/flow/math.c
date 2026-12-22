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
 * The modes of a formula's boxes (math_internal.h), what is common to the layout of every element, and the row.
 *
 * A child of a math box is sized and laid out as an atomic inline is, by the block mode's own functions
 * (glay__block_atom_ask()): at its fit-content size in the parent's content box, in its own writing mode, its result held.
 * With all of them answered, the element's arrange function places them.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "block_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "math_items.h"
#include "paragraph_internal.h"

void glay__math_modes_init(GLAY_MathModes * modes, const GLAY_BlockModeData * base) {
  modes->block_data = *base;
  modes->block_data.math = true;
  modes->line_data = modes->root_data = modes->anonymous_data = modes->block_data;
  modes->line_data.atomic = true;
  modes->root_data.principal = true;
  modes->anonymous_data.anonymous = true;
  modes->block = (GLAY_Mode){.name = "math", .step = glay__block_step, .release = glay__block_release, .ctx = &modes->block_data};
  modes->line = modes->root = modes->anonymous = modes->block;
  modes->line.name = "inline math";
  modes->line.ctx = &modes->line_data;
  modes->root.ctx = &modes->root_data;
  modes->anonymous.name = "anonymous mrow";
  modes->anonymous.ctx = &modes->anonymous_data;
}

/* MathML Core, "Layout of <mrow>". With no operator built, no child is embellished. */
GLAY_Result glay__math_arrange_row(GLAY_MathArrangement * m, GLAY_Error * error) {
  GLAY_MathRow row;
  (void)error;
  glay__math_row_init(&row, true);
  for (size_t i = 0; i < m->count; i++) {
    GLAY_MathRowChild child;
    memset(&child, 0, sizeof child);
    child.box = m->kids[i].metrics;
    glay__math_row_add(&row, &child, &m->kids[i].place, m->clamped);
  }
  glay__math_row_finish(&row, &m->content, m->clamped);
  return GLAY_OK;
}

static GLAY_MathArrange arrange_of(GLAY_MathElement element) {
  switch (element) {
  case GLAY_MATH_ELEMENT_ROW: return glay__math_arrange_row;
  case GLAY_MATH_ELEMENT_TOKEN: return NULL;
  case GLAY_MATH_ELEMENT_OPERATOR: return glay__math_arrange_operator;
  case GLAY_MATH_ELEMENT_SPACE:
  case GLAY_MATH_ELEMENT_PADDED: return glay__math_arrange_space;
  case GLAY_MATH_ELEMENT_FRACTION: return glay__math_arrange_fraction;
  case GLAY_MATH_ELEMENT_SQRT:
  case GLAY_MATH_ELEMENT_ROOT: return glay__math_arrange_radical;
  case GLAY_MATH_ELEMENT_SUB:
  case GLAY_MATH_ELEMENT_SUP:
  case GLAY_MATH_ELEMENT_SUBSUP:
  case GLAY_MATH_ELEMENT_UNDER:
  case GLAY_MATH_ELEMENT_OVER:
  case GLAY_MATH_ELEMENT_UNDEROVER:
  case GLAY_MATH_ELEMENT_MULTISCRIPTS: return glay__math_arrange_scripts;
  case GLAY_MATH_ELEMENT_TABLE: return glay__math_arrange_table;
  }
  return NULL;
}

bool glay__math_arranged(const GLAY_Box * box) {
  const GLAY_BoxMath * math = glay__box_math(box);
  return math && arrange_of(math->element) != NULL;
}

/* ---- what the arrange functions share ---- */

GLAY_Result glay__math_read_font(GLAY_MathArrangement * m, GLAY_MathFont * font, GLAY_MathConstants * constants, GLAY_Error * error) {
  const GLAY_FontEntry * fe = NULL;
  double size = 0;
  GLAY_Result r = glay__inline_fonts_for(m->inl, m->style, &fe, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A math box whose font matches no face was generated", "font-family");
  }
  glay__inline_read_size(m->inl, m->style, &size, m->clamped);
  if ((r = glay__math_font_init(font, fe->match.faces[0],
           fe->match.variations ? fe->match.variations[0] : NULL, size, m->allocator, error)) == GLAY_OK &&
      constants) {
    r = glay__math_constants_read(font, constants, m->clamped, error);
  }
  return r;
}

GLAY_Result glay__math_read_length(GLAY_MathArrangement * m, const char * name, const GLAY_Unit * basis, GLAY_MathLength * out,
    GLAY_Error * error) {
  const GLAY_StyledTree * tree = m->inl->tree;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (!glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_LENGTH)) {
    return GLAY_OK;
  }
  if ((r = tree->math_length(tree->user, glay_box_node(m->box), name, m->style, basis, &kind, &out->value, m->clamped, error)) == GLAY_OK) {
    out->given = kind == GLAY_LENGTH_RESOLVED;
  }
  return r;
}

GLAY_LogicalRect glay__math_rect(const GLAY_MathArrangement * m, GLAY_Unit inline_offset, GLAY_Unit rise, GLAY_Unit inline_size,
    GLAY_Unit block_size) {
  GLAY_LogicalRect r;
  r.offset.inline_offset = glay_unit_add(m->origin.inline_offset, inline_offset, m->clamped);
  r.offset.block_offset = glay_unit_add(m->origin.block_offset, glay_unit_sub(m->content.ascent, rise, m->clamped), m->clamped);
  r.size.inline_size = inline_size;
  r.size.block_size = block_size;
  return r;
}

GLAY_Result glay__math_draw(GLAY_MathArrangement * m, const GLAY_MathItem * items, size_t count, GLAY_Error * error) {
  GLAY_FragmentMath * math = NULL;
  GLAY_Result r = count ? glay__math_items_make(m->allocator, items, count, &math, m->clamped, error) : GLAY_OK;
  if (r == GLAY_OK && math) {
    glay__fragment_builder_set_math(m->builder, math);
  }
  return r;
}

/* ---- the children ---- */

GLAY_Result glay__math_kids_find(GLAY_ModeStep * step, BlockLocal * l, bool measuring, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const GLAY_Box * first = glay_box_first_child(glay_step_box(step));
  size_t n = 0;
  GLAY_Result r;
  l->math = true;
  l->child = NULL;
  for (const GLAY_Box * k = first; k; k = glay_box_next_sibling(k)) {
    if (glay__box_out_of_flow(k)) {
      /* The text places none: at the content box's start corner, where a flex container's is with nothing aligning it. */
      GLAY_Oof e;
      if (measuring) {
        continue;
      }
      memset(&e, 0, sizeof e);
      e.box = k;
      e.rect.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
      e.rect.offset.block_offset = glay__block_content_block_start(l);
      e.rect.size.inline_size = l->content_inline;
      e.static_flow = l->flow;
      e.child = SIZE_MAX;
      if ((r = glay__oof_add(a, &l->oof, &e, error)) != GLAY_OK) {
        return r;
      }
    }
    else {
      n++;
    }
  }
  l->atom = l->atom_count = 0;
  if (!n) {
    return GLAY_OK;
  }
  l->atoms = (GLAY_InlineAtom *)a->calloc_fn(a->ctx, n, sizeof *l->atoms);
  l->held = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, n, sizeof *l->held);
  l->kids = (GLAY_MathKid *)a->calloc_fn(a->ctx, n, sizeof *l->kids);
  if (!l->atoms || !l->held || !l->kids) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory holding the children of a math box", NULL);
  }
  for (const GLAY_Box * k = first; k; k = glay_box_next_sibling(k)) {
    if (!glay__box_out_of_flow(k)) {
      l->atoms[l->atom_count].box = l->kids[l->atom_count].box = k;
      l->atom_count++;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__math_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Box * k = l->atoms[l->atom].box;
  GLAY_Unit fit;
  if (!glay_box_anonymous(k)) {
    return glay__block_atom_ask(data, step, l, error);
  }
  /* An anonymous row has no margins, border, padding or sizes: its fit-content size (CSS Sizing 3, 5.1). */
  l->child = k;
  if (!l->child_sized) {
    GLAY_Size cb = {GLAY_SIZE_DEFINITE, l->content_inline};
    glay__block_ask_measure(step, l, &cb);
    *glay_step_state(step) = 4;
    return GLAY_OK;
  }
  fit = glay_unit_min_of(l->child_sizes.max_content, glay_unit_max_of(l->child_sizes.min_content, l->content_inline));
  glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, fit, glay_step_space(step)->environment,
      &l->scrollport, &l->child_space);
  l->child_space.content_inline = true;
  *glay_step_state(step) = 5;
  glay_step_layout(step, k, &l->child_space);
  return GLAY_OK;
}

static GLAY_Result arrange(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_MathPass pass, GLAY_MathBox * out, GLAY_Error * error) {
  GLAY_MathArrangement m;
  GLAY_Result r;
  memset(&m, 0, sizeof m);
  m.box = l->box;
  m.style = glay__block_style_of(l->box);
  m.props = data->props;
  m.inl = data->inl;
  m.allocator = l->allocator;
  m.pass = pass;
  m.kids = l->kids;
  m.count = l->atom_count;
  m.clamped = &l->clamped;
  if (pass == GLAY_MATH_PASS_LAYOUT) {
    m.available = l->content_inline;
    m.origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    m.origin.block_offset = glay__block_content_block_start(l);
    m.builder = l->builder;
  }
  if ((r = arrange_of(glay__box_math(l->box)->element)(&m, error)) == GLAY_OK) {
    *out = m.content;
  }
  return r;
}

GLAY_Result glay__math_measure(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error) {
  GLAY_MathBox out;
  GLAY_Result r;
  for (int max = 0; max < 2; max++) {
    for (size_t i = 0; i < l->atom_count; i++) {
      memset(&l->kids[i].metrics, 0, sizeof l->kids[i].metrics);
      l->kids[i].metrics.inline_size = max ? l->atoms[i].contribution.max_content : l->atoms[i].contribution.min_content;
    }
    if ((r = arrange(data, l, max ? GLAY_MATH_PASS_MAX : GLAY_MATH_PASS_MIN, &out, error)) != GLAY_OK) {
      return r;
    }
    *(max ? &l->acc.max_content : &l->acc.min_content) = out.inline_size;
  }
  return GLAY_OK;
}

/* ---- metrics ("Box Model") ---- */

/* `italic` of an inner box, as that of the box `edge` larger at its inline end; none stays none. */
static GLAY_Unit italic_past(GLAY_Unit italic, GLAY_Unit edge, bool * clamped) {
  return glay_unit_cmp(italic, glay_unit_zero()) == 0 ? italic : glay_unit_add(italic, edge, clamped);
}

void glay__math_outputs(BlockLocal * l, GLAY_LogicalSize size, GLAY_MathMetrics * out) {
  memset(out, 0, sizeof *out);
  if (l->contain_layout) {
    return; /* its baselines are not its content's (CSS Containment 2, 3.3), and what is told from them is not either */
  }
  *out = l->math_content;
  out->italic_correction = italic_past(l->math_content.italic_correction,
      glay_unit_add(l->padding.inline_end, l->border.inline_end, &l->clamped), &l->clamped);
  if (!out->has_ink || !l->baselines.has_first) {
    out->has_ink = false;
    return;
  }
  /* "if the line-over border is positive then the ink-over baseline is set to the line-over edge of the border box", and so
     for the line-under one. */
  if (glay_unit_cmp(l->border.block_start, glay_unit_zero()) > 0) {
    out->ink_ascent = l->baselines.first;
  }
  if (glay_unit_cmp(l->border.block_end, glay_unit_zero()) > 0) {
    out->ink_descent = glay_unit_sub(size.block_size, l->baselines.first, &l->clamped);
  }
}

/* The metrics of the margin box of a child that was laid out. */
static void metrics_of(BlockLocal * l, size_t i) {
  const GLAY_InlineAtom * at = &l->atoms[i];
  const GLAY_Fragment * f = at->fragment;
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(l->held[i]);
  const GLAY_LogicalSize size = glay_fragment_size_in(f, &l->flow);
  const GLAY_Baselines b = glay_fragment_baselines(f);
  GLAY_MathBox * m = &l->kids[i].metrics;
  memset(m, 0, sizeof *m);
  m->inline_size = glay_unit_add(glay_unit_add(at->margin_inline_start, size.inline_size, &l->clamped), at->margin_inline_end, &l->clamped);
  if (b.has_first && glay_fragment_flow(f)->writing_mode == l->flow.writing_mode) {
    m->ascent = glay_unit_add(at->margin_block_start, b.first, &l->clamped);
    m->descent = glay_unit_add(glay_unit_sub(size.block_size, b.first, &l->clamped), at->margin_block_end, &l->clamped);
    /* A margin counts as ink, as a border does, to its outer edge. "The baselines of the margin box are the same as the one of
       the border box", so the text has it out; both pinned browsers have a bar and a radical sign clear of it. */
    m->ink_ascent = o->math.has_ink && glay_unit_to_raw(at->margin_block_start) == 0 ? o->math.ink_ascent : m->ascent;
    m->ink_descent = o->math.has_ink && glay_unit_to_raw(at->margin_block_end) == 0 ? o->math.ink_descent : m->descent;
    m->italic_correction = italic_past(o->math.italic_correction, at->margin_inline_end, &l->clamped);
  }
  else {
    /* A box with no alphabetic baseline of its own stands on the parent's: one is synthesized from the line-under edge of
       its margin box (CSS Inline 3, 4.1), as for any atomic inline. */
    m->ascent = m->ink_ascent = glay_unit_add(glay_unit_add(at->margin_block_start, size.block_size, &l->clamped), at->margin_block_end, &l->clamped);
  }
}

/* Child `i` in the fragment, its margin box at `at` of this box. */
static GLAY_Result put(const GLAY_BlockModeData * data, BlockLocal * l, size_t i, GLAY_LogicalOffset at, GLAY_Error * error) {
  const GLAY_InlineAtom * k = &l->atoms[i];
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(k->box);
  const bool anonymous = glay_box_anonymous(k->box);
  const GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
  const GLAY_LogicalSize size = glay_fragment_size_in(k->fragment, &l->flow);
  GLAY_LogicalOffset moved;
  size_t index;
  GLAY_Result r;
  l->child = k->box;
  l->child_used_start = k->margin_inline_start;
  l->child_used_end = k->margin_inline_end;
  l->child_margin_start = k->margin_block_start;
  l->child_margin_end = k->margin_block_end;
  at.inline_offset = glay_unit_add(at.inline_offset, k->margin_inline_start, &l->clamped);
  at.block_offset = glay_unit_add(at.block_offset, k->margin_block_start, &l->clamped);
  glay__block_inflow_reach(l, glay_unit_add(glay_unit_add(at.inline_offset, size.inline_size, &l->clamped), k->margin_inline_end, &l->clamped),
      glay_unit_add(glay_unit_add(at.block_offset, size.block_size, &l->clamped), k->margin_block_end, &l->clamped));
  moved = at;
  if ((!anonymous && (r = glay__relative_offset(data->props, style, &basis, &moved, &l->clamped, error)) != GLAY_OK) ||
      (r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(k->fragment), moved, error)) != GLAY_OK) {
    return r;
  }
  index = glay__fragment_builder_child_count(l->builder) - 1;
  if ((r = glay__block_record_used(l, index, false, false, error)) != GLAY_OK ||
      (!anonymous && (r = glay__mark_sticky(data->props, l->allocator, style, &l->flow, basis.inline_size, false, l->builder, index,
                          NULL, &l->clamped, error)) != GLAY_OK)) {
    return r;
  }
  return glay__block_oof_from_child(l, l->held[i], error);
}

GLAY_Result glay__math_lay_out(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error) {
  GLAY_LogicalOffset origin;
  GLAY_MathBox content;
  GLAY_Result r;
  for (size_t i = 0; i < l->atom_count; i++) {
    metrics_of(l, i);
  }
  if ((r = arrange(data, l, GLAY_MATH_PASS_LAYOUT, &content, error)) != GLAY_OK) {
    return r;
  }
  origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  origin.block_offset = glay__block_content_block_start(l);
  if (glay__box_math(l->box)->centered && glay_unit_cmp(l->content_inline, content.inline_size) > 0) {
    /* A formula set by itself is in the middle of its content box, and at its start edge where it is wider (both pinned
       browsers, in both directions; the corpus's math-block-*). */
    origin.inline_offset = glay_unit_add(origin.inline_offset, glay__math_centered(l->content_inline, content.inline_size, &l->clamped),
        &l->clamped);
  }
  for (size_t i = 0; i < l->atom_count; i++) {
    const GLAY_MathKid * k = &l->kids[i];
    GLAY_LogicalOffset at;
    at.inline_offset = glay_unit_add(origin.inline_offset, k->place.inline_offset, &l->clamped);
    at.block_offset = glay_unit_add(origin.block_offset,
        glay__math_block_offset(&content, k->place.rise, k->metrics.ascent, k->metrics.descent, false, &l->clamped), &l->clamped);
    if ((r = put(data, l, i, at, error)) != GLAY_OK) {
      return r;
    }
  }
  l->child = NULL;
  l->leading = false;
  l->placed = true;
  l->pos = glay_unit_add(content.ascent, content.descent, &l->clamped);
  l->baselines.has_first = l->baselines.has_last = true;
  l->baselines.first = l->baselines.last = glay_unit_add(origin.block_offset, content.ascent, &l->clamped);
  l->math_content.has_ink = l->atom_count != 0;
  l->math_content.ink_ascent = content.ink_ascent;
  l->math_content.ink_descent = content.ink_descent;
  l->math_content.italic_correction = content.italic_correction;
  return GLAY_OK;
}

GLAY_MathElement glay__math_element(const char * name) {
  static const struct {
    const char * name;
    GLAY_MathElement element;
  } elements[] = {
      {"mi", GLAY_MATH_ELEMENT_TOKEN},
      {"mn", GLAY_MATH_ELEMENT_TOKEN},
      {"ms", GLAY_MATH_ELEMENT_TOKEN},
      {"mtext", GLAY_MATH_ELEMENT_TOKEN},
      {"annotation", GLAY_MATH_ELEMENT_TOKEN}, /* ("The layout algorithm ... is the same as the mtext element") */
      {"annotation-xml", GLAY_MATH_ELEMENT_TOKEN},
      {"mo", GLAY_MATH_ELEMENT_OPERATOR},
      {"mspace", GLAY_MATH_ELEMENT_SPACE},
      {"mpadded", GLAY_MATH_ELEMENT_PADDED},
      {"mfrac", GLAY_MATH_ELEMENT_FRACTION},
      {"msqrt", GLAY_MATH_ELEMENT_SQRT},
      {"mroot", GLAY_MATH_ELEMENT_ROOT},
      {"msub", GLAY_MATH_ELEMENT_SUB},
      {"msup", GLAY_MATH_ELEMENT_SUP},
      {"msubsup", GLAY_MATH_ELEMENT_SUBSUP},
      {"munder", GLAY_MATH_ELEMENT_UNDER},
      {"mover", GLAY_MATH_ELEMENT_OVER},
      {"munderover", GLAY_MATH_ELEMENT_UNDEROVER},
      {"mmultiscripts", GLAY_MATH_ELEMENT_MULTISCRIPTS},
      {"mtable", GLAY_MATH_ELEMENT_TABLE},
  };
  for (size_t i = 0; i < sizeof elements / sizeof elements[0]; i++) {
    if (!strcmp(elements[i].name, name)) {
      return elements[i].element;
    }
  }
  return GLAY_MATH_ELEMENT_ROW;
}

bool glay__math_style_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->math_style), "compact");
}

bool glay__math_shift_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->math_shift), "compact");
}
