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
 * A row stretches its operators to its other children along the block axis, and an element with something under or over its
 * base stretches both along the inline axis: those are laid out after the rest (glay__math_next()). An embellished operator
 * that is told a size hands it on to its core and finds none for that, so each `mo` is asked for at most two sizes however
 * deep it is nested.
 *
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

/* MathML Core, "Layout of <mrow>". */
GLAY_Result glay__math_arrange_row(GLAY_MathArrangement * m, GLAY_Error * error) {
  const GLAY_BoxMath * math = glay__box_math(m->box);
  GLAY_MathRow row;
  (void)error;
  glay__math_row_init(&row, math->formula || !math->embellishment.core);
  for (size_t i = 0; i < m->count; i++) {
    GLAY_MathRowChild child;
    memset(&child, 0, sizeof child);
    child.box = m->kids[i].metrics;
    child.embellished = m->kids[i].embellished;
    child.lspace = m->kids[i].op.lspace;
    child.rspace = m->kids[i].op.rspace;
    glay__math_row_add(&row, &child, &m->kids[i].place, m->clamped);
  }
  glay__math_row_finish(&row, &m->content, m->clamped);
  return GLAY_OK;
}

static GLAY_MathArrange arrange_of(GLAY_MathElement element) {
  switch (element) {
  case GLAY_MATH_ELEMENT_ROW: return glay__math_arrange_row;
  case GLAY_MATH_ELEMENT_TOKEN:
  case GLAY_MATH_ELEMENT_OPERATOR:
  case GLAY_MATH_ELEMENT_TABLE: return NULL; /* a block container's content, and a table's */
  case GLAY_MATH_ELEMENT_SPACE:
  case GLAY_MATH_ELEMENT_PADDED: return glay__math_arrange_space;
  case GLAY_MATH_ELEMENT_FRACTION: return glay__math_arrange_fraction;
  case GLAY_MATH_ELEMENT_SQRT:
  case GLAY_MATH_ELEMENT_ROOT: return glay__math_arrange_radical;
  case GLAY_MATH_ELEMENT_ENCLOSE: return glay__math_arrange_enclose;
  case GLAY_MATH_ELEMENT_STACK:
  case GLAY_MATH_ELEMENT_LONG_DIVISION: return glay__math_arrange_stack;
  case GLAY_MATH_ELEMENT_STACK_GROUP:
  case GLAY_MATH_ELEMENT_STACK_ROW:
  case GLAY_MATH_ELEMENT_STACK_STYLE:
  case GLAY_MATH_ELEMENT_STACK_NUMBER:
  case GLAY_MATH_ELEMENT_STACK_CARRIES:
  case GLAY_MATH_ELEMENT_STACK_CARRY:
  case GLAY_MATH_ELEMENT_STACK_LINE: return glay__math_arrange_row; /* (never asked: the stack lays them out) */
  case GLAY_MATH_ELEMENT_SUB:
  case GLAY_MATH_ELEMENT_SUP:
  case GLAY_MATH_ELEMENT_SUBSUP:
  case GLAY_MATH_ELEMENT_UNDER:
  case GLAY_MATH_ELEMENT_OVER:
  case GLAY_MATH_ELEMENT_UNDEROVER:
  case GLAY_MATH_ELEMENT_MULTISCRIPTS: return glay__math_arrange_scripts;
  }
  return NULL;
}

bool glay__math_arranged(const GLAY_Box * box) {
  const GLAY_BoxMath * math = glay__box_math(box);
  return math && arrange_of(math->element) != NULL;
}

/* ---- what the arrange functions share ---- */

GLAY_Result glay__math_font_of(GLAY_InlineEnv * inl, const GMARK_CSS_Computed_Style * style, GLAY_TextStore * store, GLAY_MathFont * font,
    bool * clamped, GLAY_Error * error) {
  GLAYINLINE_TextStyle ts;
  const GLAY_FontEntry * f = NULL;
  const GFNT_Variation * variation = NULL;
  double size = 0;
  GLAY_Result r;
  if ((r = glay__inline_text_style(inl, style, &ts, clamped, error)) != GLAY_OK ||
      (r = glay__inline_fonts_for(inl, style, &f, error)) != GLAY_OK ||
      (r = glay__text_first_font(&inl->t, style, &ts, &f->match, store, &variation, &size, error)) != GLAY_OK) {
    return r;
  }
  r = glay__math_font_init(font, ts.faces[gfnt_first_available_face(ts.faces, ts.face_count)], variation, size, store->a, error);
  font->em_px = ts.size;
  return r;
}

GLAY_Result glay__math_read_font(GLAY_MathArrangement * m, GLAY_MathFont * font, GLAY_MathConstants * constants, GLAY_Error * error) {
  GLAY_Result r = glay__math_font_of(m->inl, m->style, m->store, font, m->clamped, error);
  return r == GLAY_OK && constants ? glay__math_constants_read(font, constants, m->clamped, error) : r;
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
  r.offset.block_offset = glay_unit_add(m->origin.block_offset,
      m->under_first ? glay_unit_sub(glay_unit_add(m->content.descent, rise, m->clamped), block_size, m->clamped)
                     : glay_unit_sub(m->content.ascent, rise, m->clamped),
      m->clamped);
  r.size.inline_size = inline_size;
  r.size.block_size = block_size;
  return r;
}

GLAY_Result glay__math_draw(GLAY_MathArrangement * m, const GLAY_MathItem * items, size_t count, GLAY_Error * error) {
  GLAY_FragmentMath * math = NULL;
  GLAY_Result r = count && m->builder ? glay__math_items_make(m->allocator, items, count, &math, m->clamped, error) : GLAY_OK;
  if (r == GLAY_OK && math) {
    glay__fragment_builder_set_math(m->builder, math);
  }
  return r;
}

/* ---- the children ---- */

static void shape_find(const GLAY_BlockModeData * data, BlockLocal * l) {
  const GLAY_BoxMath * math = glay__box_math(l->box);
  GLAY_MathShape shape = GLAY_MATH_SHAPE_ROW;
  switch (math->element) {
  case GLAY_MATH_ELEMENT_FRACTION:
  case GLAY_MATH_ELEMENT_ROOT: shape = l->atom_count == 2 ? GLAY_MATH_SHAPE_OWN : GLAY_MATH_SHAPE_ROW; break;
  case GLAY_MATH_ELEMENT_SUB:
  case GLAY_MATH_ELEMENT_SUP:
  case GLAY_MATH_ELEMENT_SUBSUP:
  case GLAY_MATH_ELEMENT_UNDER:
  case GLAY_MATH_ELEMENT_OVER:
  case GLAY_MATH_ELEMENT_UNDEROVER:
  case GLAY_MATH_ELEMENT_MULTISCRIPTS:
    shape = glay__math_scripts_shape(data->props, data->inl, l->box, l->kids, l->atom_count);
    break;
  case GLAY_MATH_ELEMENT_ROW: break;
  default: shape = GLAY_MATH_SHAPE_OWN; break;
  }
  l->math_shape = (uint8_t)shape;
}

GLAY_Result glay__math_kids_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const GLAY_Box * const box = glay_step_box(step), * const first = glay__math_kid_first(box);
  size_t n = 0;
  GLAY_Result r;
  l->math = true;
  l->child = NULL;
  for (const GLAY_Box * k = first; k; k = glay__math_kid_next(box, k)) {
    if (glay__box_out_of_flow(k)) {
      /* The text places none: at the content box's start corner, where a flex container's is with nothing aligning it. */
      GLAY_Oof e;
      if (measuring || l->brk.from) {
        continue; /* (that corner is in its first fragment) */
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
  if (measuring && glay__math_breaks(data->inl, box) && (r = glay__math_lines_start(data, l, &n, error)) != GLAY_OK) {
    return r;
  }
  l->atom = l->atom_count = 0;
  if (!n) {
    if (glay__box_math(box)->element == GLAY_MATH_ELEMENT_STACK || glay__box_math(box)->element == GLAY_MATH_ELEMENT_LONG_DIVISION) {
      shape_find(data, l); /* it may have parts */
    }
    return GLAY_OK;
  }
  l->atoms = (GLAY_InlineAtom *)a->calloc_fn(a->ctx, n, sizeof *l->atoms);
  l->held = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, n, sizeof *l->held);
  l->kids = (GLAY_MathKid *)a->calloc_fn(a->ctx, n, sizeof *l->kids);
  if (!l->atoms || !l->held || !l->kids) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory holding the children of a math box", NULL);
  }
  for (const GLAY_Box * k = l->math_lines ? glay__math_lines_leaf(l->math_lines, 0) : first; k;
       k = !l->math_lines ? glay__math_kid_next(box, k) : l->atom_count < n ? glay__math_lines_leaf(l->math_lines, l->atom_count) : NULL) {
    if (!glay__box_out_of_flow(k)) {
      GLAY_MathKid * kid = &l->kids[l->atom_count];
      const GLAY_BoxMath * math = glay__box_math(k);
      l->atoms[l->atom_count].box = kid->box = k;
      kid->embellished = math && math->embellishment.core;
      if (kid->embellished && (r = glay__math_operator_read(data->props, data->inl, k, &kid->op, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      l->atom_count++;
    }
  }
  shape_find(data, l);
  return GLAY_OK;
}

static void metrics_of(BlockLocal * l, size_t i);

/* The parts of the layout of a box that stretches its operators. */
enum {
  ROUND_REST = 0, /* what is not stretched, and every child of a box that stretches none of its own */
  ROUND_ALONE,    /* with none of those, the operators as nothing stretches them */
  ROUND_STRETCH,  /* the operators, stretched to what was laid out before */
  ROUND_SHOWN,    /* of a formula that may be broken: what stands in for operators at a break */
  ROUND_DONE
};

/* Whether the box itself is told a size to stretch to. */
static bool told(const GLAY_ModeStep * step, const BlockLocal * l) {
  const GLAY_MathStretchKind kind = glay_step_space(step)->math_stretch.kind;
  return !l->orthogonal && (kind == GLAY_MATH_STRETCH_INLINE || kind == GLAY_MATH_STRETCH_BLOCK);
}

/* Whether child `i` leads to the core of the embellished operator that the box is, and so takes what the box is told: "the one
   in-flow child that is an embellished operator" of a row, the base of scripts. */
static bool leads_to_core(const BlockLocal * l, size_t i) {
  const GLAY_BoxMath * math = glay__box_math(l->box);
  const void * core = math->embellishment.core;
  if (math->element == GLAY_MATH_ELEMENT_FRACTION && l->math_shape != GLAY_MATH_SHAPE_ROW) {
    return false; /* (the text hands it to the numerator; neither browser does) */
  }
  return core && l->kids[i].embellished && glay__box_math(l->kids[i].box)->embellishment.core == core;
}

/* Whether the box finds what child `i` is to be stretched to: in a row that is told no size, "embellished operators with a
   stretchy property and block stretch axis"; under, over and as a base, those with an inline one, but for a base that takes what
   the box is told. */
static bool stretched_here(const GLAY_ModeStep * step, const BlockLocal * l, size_t i) {
  const GLAY_MathKid * k = &l->kids[i];
  if (!k->embellished || !k->op.stretchy) {
    return false;
  }
  return l->math_shape == GLAY_MATH_SHAPE_ROW ? !k->op.stretches_inline && !told(step, l)
      : l->math_shape == GLAY_MATH_SHAPE_UNDER_OVER ? k->op.stretches_inline && !(told(step, l) && leads_to_core(l, i))
                                                   : false;
}

bool glay__math_next(GLAY_ModeStep * step, BlockLocal * l) {
  if (l->math_round >= ROUND_SHOWN) {
    return l->atom < l->atom_count;
  }
  for (;;) {
    size_t stretched = 0;
    for (; l->atom < l->atom_count; l->atom++) {
      if (stretched_here(step, l, l->atom) == (l->math_round != ROUND_REST)) {
        return true;
      }
    }
    for (size_t i = 0; i < l->atom_count; i++) {
      stretched += stretched_here(step, l, i);
    }
    if (!stretched || l->math_round == ROUND_STRETCH) {
      return false;
    }
    memset(&l->math_stretch, 0, sizeof l->math_stretch);
    l->math_stretch.kind = l->math_shape == GLAY_MATH_SHAPE_ROW ? GLAY_MATH_STRETCH_BLOCK : GLAY_MATH_STRETCH_INLINE;
    if (l->math_round == ROUND_REST && stretched == l->atom_count) {
      l->math_round = ROUND_ALONE;
      l->math_refusals = l->refusal_count;
    }
    else {
      /* "The unconstrained target sizes Uascent and Udescent", the greatest ink of what is laid out; or "the target size T",
         the greatest inline size of a margin box. */
      bool any = false;
      for (size_t i = 0; i < l->atom_count; i++) {
        if (l->held[i]) {
          const GLAY_MathKid * k = &l->kids[i];
          metrics_of(l, i);
          if (l->math_shape != GLAY_MATH_SHAPE_ROW) {
            l->math_stretch.inline_size = any ? glay_unit_max_of(l->math_stretch.inline_size, k->metrics.inline_size) : k->metrics.inline_size;
            any = true;
            continue;
          }
          l->math_stretch.ascent = any ? glay_unit_max_of(l->math_stretch.ascent, k->over) : k->over;
          l->math_stretch.descent = any ? glay_unit_max_of(l->math_stretch.descent, k->under) : k->under;
          any = true;
        }
      }
      if (l->math_round == ROUND_ALONE) {
        l->refusal_count = l->math_refusals; /* the same boxes say them again */
      }
      l->math_round = ROUND_STRETCH;
    }
    l->atom = 0;
  }
}

/* What the current child is told to be stretched to, its layout just asked for: what the box found, or the box's own, which
   the child that leads to its core takes. A child across the block axis has no such size. */
static void tell_stretch(const GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_BoxMath * math = glay__box_math(l->box);
  if (l->math_round == ROUND_SHOWN) {
    l->child_space.math_stretch.kind = GLAY_MATH_STRETCH_SHOWN;
  }
  else if (glay_step_space(step)->math_stretch.kind == GLAY_MATH_STRETCH_SHOWN) {
    /* On to the core, through whatever embellishes it. */
    if (math->embellishment.core && l->kids[l->atom].embellished &&
        glay__box_math(l->kids[l->atom].box)->embellishment.core == math->embellishment.core) {
      l->child_space.math_stretch.kind = GLAY_MATH_STRETCH_SHOWN;
    }
    else if (stretched_here(step, l, l->atom)) {
      l->child_space.math_stretch = l->math_stretch;
    }
  }
  else if (stretched_here(step, l, l->atom)) {
    l->child_space.math_stretch = l->math_stretch;
  }
  else if (told(step, l) && leads_to_core(l, l->atom)) {
    l->child_space.math_stretch = glay_step_space(step)->math_stretch;
  }
}

GLAY_Result glay__math_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Box * k = l->atoms[l->atom].box;
  GLAY_Unit fit;
  if (!glay_box_anonymous(k) || glay__table_wrapper(k)) {
    GLAY_Result r = glay__block_atom_ask(data, step, l, error);
    if (r == GLAY_OK && *glay_step_state(step) == 5) {
      tell_stretch(step, l);
    }
    return r;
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
  tell_stretch(step, l);
  *glay_step_state(step) = 5;
  glay_step_layout(step, k, &l->child_space);
  return GLAY_OK;
}

/* Whether the block starts at the line-under side, as in `vertical-lr` alone: what is above the baseline is then after it. */
static bool under_first(const BlockLocal * l) {
  return !glay__inline_over_at_block_start(&l->flow);
}

static GLAY_Result arrange(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_MathPass pass, bool draws, GLAY_MathBox * out, GLAY_Error * error) {
  GLAY_MathArrangement m;
  GLAY_TextStore store = {l->allocator, NULL, 0, 0};
  GLAY_Result r;
  memset(&m, 0, sizeof m);
  m.store = &store;
  m.under_first = under_first(l);
  m.box = l->box;
  m.style = glay__block_style_of(l->box);
  m.props = data->props;
  m.inl = data->inl;
  m.allocator = l->allocator;
  m.pass = pass;
  m.shape = (GLAY_MathShape)l->math_shape;
  m.kids = l->kids;
  m.count = l->atom_count;
  m.clamped = &l->clamped;
  if (pass == GLAY_MATH_PASS_LAYOUT) {
    m.available = l->content_inline;
    m.origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    m.origin.block_offset = glay__block_content_block_start(l);
    m.builder = draws ? l->builder : NULL;
    m.parts = &l->math_parts;
  }
  if ((r = arrange_of(glay__box_math(l->box)->element)(&m, error)) == GLAY_OK) {
    *out = m.content;
  }
  glay__text_store_free(&store);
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
    if (l->math_lines) {
      if ((r = glay__math_lines_measure(data, l, max, &out.inline_size, error)) != GLAY_OK) {
        return r;
      }
    }
    else if ((r = arrange(data, l, max ? GLAY_MATH_PASS_MAX : GLAY_MATH_PASS_MIN, false, &out, error)) != GLAY_OK) {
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
  GLAY_Unit before, after; /* the baseline, from either edge */
  bool under;
  memset(out, 0, sizeof *out);
  out->resized = l->math_content.resized;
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
  before = l->baselines.first;
  after = glay_unit_sub(size.block_size, before, &l->clamped);
  under = under_first(l);
  if (glay_unit_cmp(under ? l->border.block_end : l->border.block_start, glay_unit_zero()) > 0) {
    out->ink_ascent = under ? after : before;
  }
  if (glay_unit_cmp(under ? l->border.block_start : l->border.block_end, glay_unit_zero()) > 0) {
    out->ink_descent = under ? before : after;
  }
}

/* The metrics of the margin box of a child that was laid out. */
static void metrics_of(BlockLocal * l, size_t i) {
  const GLAY_InlineAtom * at = &l->atoms[i];
  const GLAY_Fragment * f = at->fragment;
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(l->held[i]);
  const GLAY_LogicalSize size = glay_fragment_size_in(f, &l->flow);
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
  const GLAY_Baselines b = glay_fragment_baselines(f);
  GLAY_MathMetrics own = o->math;
  GLAY_MathBox * m = &l->kids[i].metrics;
  const bool under = under_first(l);
  const GLAY_Unit margin_over = under ? at->margin_block_end : at->margin_block_start;
  const GLAY_Unit margin_under = under ? at->margin_block_start : at->margin_block_end;
  GLAY_Unit over;
  memset(m, 0, sizeof *m);
  l->kids[i].fragment = f;
  m->inline_size = glay_unit_add(glay_unit_add(at->margin_inline_start, size.inline_size, &l->clamped), at->margin_inline_end, &l->clamped);
  over = under ? glay_unit_sub(size.block_size, b.first, &l->clamped) : b.first; /* the baseline, from the line-over edge */
  if (sc && sc->scroll_container && b.has_first) {
    /* "If the position of a scroll container's first/last baseline is outside its border edge, that baseline's position is
       clamped to the border edge" (CSS Box Alignment 3, 9.1). Its ink ends at its edges too: what is past them is scrolled to. */
    const GLAY_Unit held = glay_unit_min_of(glay_unit_max_of(over, glay_unit_zero()), size.block_size);
    const GLAY_Unit down = glay_unit_sub(held, over, &l->clamped);
    over = held;
    own.ink_ascent = glay_unit_min_of(glay_unit_add(own.ink_ascent, down, &l->clamped), over);
    own.ink_descent = glay_unit_min_of(glay_unit_sub(own.ink_descent, down, &l->clamped), glay_unit_sub(size.block_size, over, &l->clamped));
  }
  if (b.has_first && glay_fragment_flow(f)->writing_mode == l->flow.writing_mode) {
    m->ascent = glay_unit_add(margin_over, over, &l->clamped);
    m->descent = glay_unit_add(glay_unit_sub(size.block_size, over, &l->clamped), margin_under, &l->clamped);
    /* A margin counts as ink, as a border does, to its outer edge. "The baselines of the margin box are the same as the one of
       the border box", so the text has it out; both pinned browsers have a bar and a radical sign clear of it. */
    m->ink_ascent = own.has_ink && glay_unit_to_raw(margin_over) == 0 ? own.ink_ascent : m->ascent;
    m->ink_descent = own.has_ink && glay_unit_to_raw(margin_under) == 0 ? own.ink_descent : m->descent;
    /* It is not what an operator is stretched over (both again). */
    l->kids[i].over = own.has_ink ? own.ink_ascent : over;
    l->kids[i].under = own.has_ink ? own.ink_descent : glay_unit_sub(size.block_size, over, &l->clamped);
    m->italic_correction = italic_past(own.italic_correction, at->margin_inline_end, &l->clamped);
  }
  else {
    /* A box with no alphabetic baseline of its own stands on the parent's: one is synthesized from the line-under edge of
       its margin box (CSS Inline 3, 4.1), as for any atomic inline. */
    m->ascent = m->ink_ascent = glay_unit_add(glay_unit_add(at->margin_block_start, size.block_size, &l->clamped), at->margin_block_end, &l->clamped);
    l->kids[i].over = glay_unit_add(size.block_size, margin_under, &l->clamped);
    l->kids[i].under = glay_unit_zero();
  }
}

GLAY_Result glay__math_put_again(const GLAY_BlockModeData * data, BlockLocal * l, size_t i, GLAY_LogicalOffset at, GLAY_LogicalOffset in, GLAY_Error * error) {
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
  moved.inline_offset = glay_unit_sub(at.inline_offset, in.inline_offset, &l->clamped);
  moved.block_offset = glay_unit_sub(at.block_offset, in.block_offset, &l->clamped);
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
  return GLAY_OK;
}

GLAY_Result glay__math_put(const GLAY_BlockModeData * data, BlockLocal * l, size_t i, GLAY_LogicalOffset at, GLAY_LogicalOffset in, GLAY_Error * error) {
  const GLAY_Result r = glay__math_put_again(data, l, i, at, in, error);
  return r != GLAY_OK ? r : glay__block_oof_from_child(l, l->held[i], error);
}

GLAY_Result glay__math_resize(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit content, bool grows,
    GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Box * parent = glay_box_parent(l->box);
  GLAY_Unit used, more;
  int by;
  GLAY_Result r;
  content = glay_unit_max_of(content, glay_unit_zero()); /* (margins may take off more than there is) */
  by = glay_unit_cmp(content, l->content_inline);
  if (by == 0 || (by > 0 && !grows) || l->orthogonal || !space->content_inline ||
      !(data->atomic || (parent && glay__box_math(parent)))) {
    return GLAY_OK;
  }
  used = glay_unit_add(content, glay_unit_sub(l->inline_size, l->content_inline, &l->clamped), &l->clamped);
  if (!data->anonymous) {
    const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
    const GLAY_Intrinsic sizes = {used, used};
    const GLAY_Size none = {GLAY_SIZE_INDEFINITE, {0}};
    GLAY_SizeValue width;
    bool needs = false;
    if ((r = glay__box_read_size(l->box, style, glay__axis_property(data->props, &l->flow, true, 0), &width, error)) != GLAY_OK) {
      return r;
    }
    if (width.kind != GLAY_SV_AUTO) {
      return GLAY_OK;
    }
    /* `min-width` and `max-width`, as where the size was found. */
    if ((r = glay__fit_inline_size(data->props, NULL, style, &space->flow, &space->percent_inline, &space->percent_inline, &space->percent_block,
             &space->percent_block, 0, &none, NULL, used, &sizes, false, &used, &needs, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  more = glay_unit_sub(used, l->inline_size, &l->clamped);
  l->math_content.resized = glay_unit_cmp(more, glay_unit_zero()) != 0;
  l->inline_size = used;
  l->content_inline = glay_unit_max_of(glay_unit_add(l->content_inline, more, &l->clamped), glay_unit_zero());
  for (size_t i = 0; i < l->oof.count; i++) {
    /* (Of the boxes kept so far, those in this box: what its children hold is taken when they are placed.) */
    l->oof.items[i].rect.size.inline_size = l->content_inline;
  }
  return GLAY_OK;
}

/* Whether a glyph made a child another size than was measured. */
static bool child_resized(const BlockLocal * l) {
  bool child = false;
  for (size_t i = 0; i < l->atom_count && !child; i++) {
    child = l->held[i] && glay_layout_result_outputs(l->held[i])->math.resized;
  }
  return child;
}

/* Fit the box to its content where a glyph may have made that another size than was measured: one in a child, a sign of the
   box's own, which can only be narrower, or the kerning of a script, which no measure knows. What is of another size for
   another reason, as a child of a percentage of the width, leaves the box as it is. */
static GLAY_Result fit(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit content, GLAY_Error * error) {
  const GLAY_MathElement e = glay__box_math(l->box)->element;
  const bool own = e == GLAY_MATH_ELEMENT_SQRT || e == GLAY_MATH_ELEMENT_ROOT || e == GLAY_MATH_ELEMENT_ENCLOSE || e == GLAY_MATH_ELEMENT_LONG_DIVISION;
  const bool kerned = (data->inl->math_extensions & GLAY_MATH_EXTENSION_KERN) &&
                      (l->math_shape == GLAY_MATH_SHAPE_SUB_SUP || l->math_shape == GLAY_MATH_SHAPE_MULTI);
  const bool child = child_resized(l);
  return own || kerned || child ? glay__math_resize(data, step, l, content, child || kerned, error) : GLAY_OK;
}

/* Where the content starts in the border box. */
static GLAY_Result origin_of(const GLAY_BlockModeData * data, const GLAY_ModeStep * step, BlockLocal * l, GLAY_LogicalOffset * out, GLAY_Error * error) {
  const GLAY_Unit content = l->math_box.inline_size;
  GLAY_LogicalOffset origin;
  GLAY_Result r;
  origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  origin.block_offset = glay__block_content_block_start(l);
  if (glay__box_math(l->box)->centered && glay_unit_cmp(l->content_inline, content) > 0) {
    /* A formula set by itself is in the middle of its content box, and at its start edge where it is wider (both pinned
       browsers, in both directions; the corpus's math-block-*). */
    origin.inline_offset = glay_unit_add(origin.inline_offset, glay__math_centered(l->content_inline, content, &l->clamped),
        &l->clamped);
  }
  if (glay__math_cell_row(l->box)) {
    const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
    const GLAY_CharacterAxis * axis = &glay_step_space(step)->character_axis;
    GLAY_Unit offset;
    if (!axis->active) {
      offset = glay__math_cell_offset(data->inl, style, l->flow.direction == GMARK_CSS_DIRECTION_RTL, l->content_inline, content,
          &l->clamped);
    }
    else if ((r = glay__math_cell_on_axis(data->inl, style, &l->flow, axis->distance, l->content_inline, content, &offset,
                  &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    origin.inline_offset = glay_unit_add(origin.inline_offset, offset, &l->clamped);
  }
  *out = origin;
  return GLAY_OK;
}

GLAY_LogicalOffset glay__math_place_of(BlockLocal * l, size_t i) {
  const GLAY_MathKid * k = &l->kids[i];
  GLAY_LogicalOffset at;
  at.inline_offset = glay_unit_add(l->math_origin.inline_offset, k->place.inline_offset, &l->clamped);
  at.block_offset = glay_unit_add(l->math_origin.block_offset,
      glay__math_block_offset(&l->math_box, k->place.rise, k->metrics.ascent, k->metrics.descent, under_first(l), &l->clamped), &l->clamped);
  return at;
}

/* The content and where it starts, and what is drawn of it. */
static GLAY_Result content_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_MathBox * content = &l->math_box;
  GLAY_Result r;
  for (size_t i = 0; i < l->atom_count; i++) {
    metrics_of(l, i);
  }
  /* The box may be of another size than it was thought, and what is drawn as wide as it is waits for that. A row draws nothing. */
  if ((r = arrange(data, l, GLAY_MATH_PASS_LAYOUT, false, content, error)) != GLAY_OK ||
      (glay__math_breaks(data->inl, l->box) &&
          (r = glay__math_lines_find(data, step, l, child_resized(l), &l->math_broken, error)) != GLAY_OK)) {
    return r;
  }
  if (l->math_broken) {
    return origin_of(data, step, l, &l->math_origin, error);
  }
  if ((r = fit(data, step, l, content->inline_size, error)) != GLAY_OK ||
      (l->math_shape != GLAY_MATH_SHAPE_ROW && (r = arrange(data, l, GLAY_MATH_PASS_LAYOUT, true, content, error)) != GLAY_OK)) {
    return r;
  }
  if (under_first(l) && glay__box_math(l->box)->element == GLAY_MATH_ELEMENT_SPACE && !l->atom_count &&
      l->content_block.kind == GLAY_SIZE_DEFINITE) {
    /* A space has no content, and its ascent is from the line-over side of a box that `depth` and the style sheet size too. */
    content->descent = glay_unit_sub(l->content_block.value, content->ascent, &l->clamped);
  }
  return origin_of(data, step, l, &l->math_origin, error);
}

GLAY_Result glay__math_lay_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error) {
  const GLAY_LogicalOffset own = {glay_unit_zero(), glay_unit_zero()};
  const GLAY_MathBox * content = &l->math_box;
  GLAY_Result r;
  *waiting = false;
  if (glay__math_breaks(data->inl, l->box) && l->math_round < ROUND_SHOWN) {
    if ((r = glay__math_lines_shown(data, l, waiting, error)) != GLAY_OK) {
      return r;
    }
    l->math_round = *waiting ? ROUND_SHOWN : ROUND_DONE;
    if (*waiting) {
      return glay__math_ask(data, step, l, error);
    }
  }
  else if (l->math_round == ROUND_SHOWN) {
    for (size_t i = 0; i < l->atom_count; i++) {
      metrics_of(l, i);
    }
    glay__math_lines_swap(l);
    l->math_round = ROUND_DONE;
  }
  if (!(l->math_parts && l->math_parts->begun) && (r = content_find(data, step, l, error)) != GLAY_OK) {
    return r;
  }
  if (l->math_parts && ((r = glay__math_stack_put(data, step, l, waiting, error)) != GLAY_OK || *waiting)) {
    return r;
  }
  if (l->math_broken && (r = glay__math_lines_put(data, l, error)) != GLAY_OK) {
    return r;
  }
  if (l->math_broken && !l->baselines.has_first) {
    return GLAY_OK; /* none of its lines is in this fragment */
  }
  for (size_t i = 0; !l->math_parts && !l->math_broken && i < l->atom_count; i++) {
    if ((r = glay__math_put(data, l, i, glay__math_place_of(l, i), own, error)) != GLAY_OK) {
      return r;
    }
  }
  l->child = NULL;
  l->leading = false;
  l->placed = true;
  l->pos = glay_unit_add(content->ascent, content->descent, &l->clamped);
  if (l->math_broken) {
    return GLAY_OK; /* (its ink is its box) */
  }
  l->baselines.has_first = l->baselines.has_last = true;
  l->baselines.first = l->baselines.last = glay_unit_add(l->math_origin.block_offset, under_first(l) ? content->descent : content->ascent, &l->clamped);
  l->math_content.has_ink = l->atom_count != 0;
  l->math_content.ink_ascent = content->ink_ascent;
  l->math_content.ink_descent = content->ink_descent;
  l->math_content.italic_correction = content->italic_correction;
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
