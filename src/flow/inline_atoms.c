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
 * Atomic inlines, leaders and outside markers (design.md §12) as objects of their paragraph, and their fragments on a
 * line.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/markup/css/css_registry.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <stdint.h>
#include <string.h>

/* Where a box with no baseline set in its line's axis, `height` thick across the line, has its baseline of kind `kind`
   (CSS Inline 3, Appendix A.3): `*over` from it to its line-over margin edge and `*under` to its line-under one. The
   under-edge baselines (text-under, ideographic-under, alphabetic) are at its line-under margin edge, the central,
   math and x-middle ones halfway, and the over-edge ones (text-over, hanging) at its line-over margin edge. */
static void synthesized_baseline(GLAYINLINE_DominantBaseline kind, double height, double * over, double * under) {
  switch (kind) {
  case GLAYINLINE_DOMINANT_BASELINE_CENTRAL:
  case GLAYINLINE_DOMINANT_BASELINE_MATHEMATICAL:
  case GLAYINLINE_DOMINANT_BASELINE_MIDDLE:
    *over = height / 2;
    *under = height / 2;
    return;
  case GLAYINLINE_DOMINANT_BASELINE_HANGING:
  case GLAYINLINE_DOMINANT_BASELINE_TEXT_TOP:
    *over = 0;
    *under = height;
    return;
  default: /* alphabetic, ideographic, text-bottom */
    *over = height;
    *under = 0;
    return;
  }
}

/* ---- atomic inlines ---- */

/* An atomic inline laid out, in its block container's flow (horizontal: inline-axis margins are left and right by its
   direction, block-axis ones top and bottom), px: its physical left margin, its border box's height, its margin box's
   width and height, and its baseline as a distance below the top of its margin box. */
typedef struct AtomBox {
  double left_margin, top_margin;
  double border_height;
  double width, height; /* the margin box: either may be negative (negative margins) */
  double ascent;
  /* Its baseline set in the line's axis (CSS Inline 3, 3.3; CSS Align 3, 9.1): none, which A.3 synthesizes from its
     margin box (`ascent` is then its block-end margin edge's); one generated from a line box, `ascent` its baseline of
     the kind layout exports (glay__inline_export_axis()) and `source` the style of that line's root inline box, from whose face the
     others are found; or one whose baselines are all at `ascent` (a scroll container's block-end margin edge, a
     replaced element's own baseline). */
  enum { ATOM_SET_NONE, ATOM_SET_LINE, ATOM_SET_FLAT } set;
  const GMARK_CSS_Computed_Style * source;
} AtomBox;

/* An atomic inline's margins, px, as their sides are called in `b->flow`: its own block container's, or an
   inter-character annotation's column (Build::block_flow). */
typedef struct AtomMargins {
  double start, end, before, after;
} AtomMargins;

static AtomMargins atom_margins(const Build * b, const GLAY_InlineAtom * at) {
  AtomMargins m = {glay_unit_to_px(at->margin_inline_start), glay_unit_to_px(at->margin_inline_end),
      glay_unit_to_px(at->margin_block_start), glay_unit_to_px(at->margin_block_end)};
  if (b->block_flow) {
    /* (The column's inline start and end are only ever summed, so they are its top and bottom whatever its direction.) */
    bool left_is_end = glay__inline_far_start(b->block_flow);
    double left = left_is_end ? m.end : m.start, right = left_is_end ? m.start : m.end;
    AtomMargins c = {m.before, m.after, right, left};
    return c;
  }
  return m;
}

bool glay__inline_atom_unstyled(const GLAY_Box * atom) {
  const GLAY_BoxReplaced * replaced = glay__box_replaced(atom);
  return (replaced && replaced->anonymous) || (glay_box_anonymous(atom) && glay__table_wrapper(atom));
}

static void atom_box(const Build * b, const GLAY_InlineAtom * at, AtomBox * out) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(at->box);
  const GMARK_CSS_Flow * own = glay_fragment_flow(at->fragment);
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  GLAY_Baselines bl = glay_fragment_baselines(at->fragment);
  GLAY_BaselineSource bs = glay__fragment_baseline_source(at->fragment);
  const GMARK_CSS_Computed_Style * source = NULL;
  const GLAY_InlineEnv * env = b->env;
  AtomMargins m = atom_margins(b, at);
  double ms = m.start, me = m.end;
  double baseline;
  /* A scroll container as its block mode laid it out (CSS Overflow 3, 3): not one whose overflow went to the viewport. */
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(at->fragment);
  /* A fieldset's overflow is its anonymous content box's (HTML, 15.3.13): its baselines are its content's. */
  bool has = false, scroll = sc && sc->scroll_container && !glay__box_fieldset(at->box);
  out->left_margin = glay__inline_far_start(b->flow) ? me : ms;
  out->top_margin = m.before;
  out->border_height = glay_unit_to_px(size.block_size);
  out->width = ms + glay_unit_to_px(size.inline_size) + me;
  out->height = out->top_margin + out->border_height + m.after;
  /* CSS Align 3, 9.1: an inline-block's alignment baseline is its last baseline (`baseline-source: auto`), or the
     first or last as `baseline-source` names; its baselines are its content's, its first and last line boxes' or
     in-flow block children's that have them. For legacy reasons, under `auto` a scroll container's last baseline is
     its block-end margin edge (CSS 2 §10.8.1: an inline-block whose overflow is not visible). A box with no baseline in
     the line's axis, an orthogonal one among them (CSS Writing Modes 4, 4.3), has one synthesized from its margin box:
     the alphabetic baseline is its line-under edge, the bottom of its margin box (CSS Inline 3, 4.1). */
  baseline = 0;
  if (gmark_css_flow_axis(own, true) == gmark_css_flow_axis(b->flow, true)) {
    const GMARK_CSS_Value * src = glay__inline_atom_unstyled(at->box) ? NULL : glay__inline_get(s, env->p.baseline_source);
    /* `auto` takes the first baseline set of an `inline-flex` or `inline-grid` (CSS Flexbox 1, 8.5; CSS Grid 2,
       #grid-baselines; CSS Inline 3, `baseline-source`) and of an `inline-table` (CSS 2, 10.8.1: its first row's). */
    bool flex = glay_box_mode(at->box) == &env->atomic_flex_mode || glay_box_mode(at->box) == &env->atomic_grid_mode ||
                glay_box_mode(at->box) == &env->atomic_math_mode || glay__table_wrapper(at->box);
    if (glay__is_keyword(src, "first") || (flex && !glay__is_keyword(src, "last"))) {
      has = bl.has_first;
      baseline = glay_unit_to_px(bl.first);
      source = bs.first;
    }
    else if (glay__is_keyword(src, "last")) {
      has = bl.has_last;
      baseline = glay_unit_to_px(bl.last);
      source = bs.last;
    }
    else if (!scroll) {
      /* A flex or grid container in it gives its first baseline here, a table none, and a scroll container its margin edge
         (GLAY_BaselineSource). */
      bool apart = bs.auto_set == GLAY_BASELINE_AUTO_APART;
      has = apart || (bl.has_last && bs.auto_set == GLAY_BASELINE_AUTO_LAST);
      baseline = glay_unit_to_px(apart ? bs.auto_at : bl.last);
      source = apart ? bs.auto_last : bs.last;
    }
    else {
      /* The scroll container's legacy last baseline set: every baseline at its block-end margin edge. */
      out->set = ATOM_SET_FLAT;
      out->source = NULL;
      out->ascent = out->height;
      return;
    }
  }
  out->set = !has ? ATOM_SET_NONE : source ? ATOM_SET_LINE : ATOM_SET_FLAT;
  out->source = source;
  if (!has) {
    out->ascent = out->height;
    return;
  }
  if (scroll) {
    /* CSS Align 3, 9.1: a baseline beyond a scroll container's border box is taken as at its edge. */
    baseline = baseline < 0 ? 0 : baseline > out->border_height ? out->border_height : baseline;
  }
  /* Its baselines are block offsets in its own flow, from its own block-start edge: in a column whose block start is
     the other side (a vertical-lr box in vertical-rl text), from the far edge. */
  if (gmark_css_flow_block_side(own, false) != gmark_css_flow_block_side(b->flow, false)) {
    baseline = out->border_height - baseline;
  }
  out->ascent = out->top_margin + baseline;
}

GLAY_Result glay__inline_marker_offset(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * item, GLAY_BaselineSource at,
    GLAY_BaselineSource marker, double * out, bool * clamped, GLAY_Error * error) {
  GMARK_CSS_Flow f = gmark_css_computed_flow(item);
  GLAYINLINE_DominantBaseline k = glay__inline_resolved_kind(glay__inline_dominant_of(env, item), &f);
  const GMARK_CSS_Computed_Style * src[2] = {at.first, marker.first};
  double e[2] = {0, 0};
  *out = 0;
  for (int i = 0; i < 2; i++) {
    GMARK_CSS_Flow sf;
    GLAYINLINE_DominantBaseline kept;
    GLAYINLINE_TextStyle ts;
    double hw = 0, hk = 0;
    GLAY_Result r;
    if (!src[i]) {
      continue;
    }
    sf = gmark_css_computed_flow(src[i]);
    kept = glay__inline_resolved_kind(GLAYINLINE_DOMINANT_BASELINE_AUTO, &sf);
    if (k == kept) {
      continue;
    }
    if ((r = glay__inline_text_style(env, src[i], &ts, clamped, error)) != GLAY_OK ||
        (r = glay__inline_baseline_height(env->a, &ts, glay__inline_writing_mode(&sf), glay__inline_text_orientation_of(&sf), k, &hw, error)) != GLAY_OK ||
        (r = glay__inline_baseline_height(env->a, &ts, glay__inline_writing_mode(&sf), glay__inline_text_orientation_of(&sf), kept, &hk, error)) != GLAY_OK) {
      return r;
    }
    /* Toward the line-over side, which is the block start but in vertical-lr. */
    e[i] = (glay__inline_over_at_block_start(&f) ? -1 : 1) * (hw - hk);
  }
  *out = e[0] - e[1];
  return GLAY_OK;
}

/* Object `ob`'s extent about its baseline, `ascent` above it and `descent` below, either of which may be negative: an
   extent that starts or ends on the wrong side of the baseline (an atomic inline's baseline outside its margin box, or
   an inline box's or a marker's line box contribution where its line height is below its content area's, CSS 2
   §10.8.1). layout-inline takes neither below zero, so the object is taken at the edge that is on the baseline's other side, and its shift
   moves it back by what that changed: the extent is where it was. Only where the baseline is what aligns it, by its
   alignment and a length shift (sub, super and percentages are lengths by now, glay__inline_shift_to()); the other alignments
   (text-top, text-bottom, middle, and the line box's top, center and bottom) place the extent whatever its baseline is.
   `*own_shift` is set when it is moved. */
static void object_extent(bool * own_shift, double ascent, double descent, GLAYINLINE_InlineObject * ob) {
  if (ascent < 0 || descent < 0) {
    double extra = ascent < 0 ? ascent : -descent;
    if (ascent < 0) {
      descent += ascent;
      ascent = 0;
    }
    else {
      ascent += descent;
      descent = 0;
    }
    if (ob->alignment == GLAYINLINE_ALIGNMENT_BASELINE &&
        (ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_NONE || ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_LENGTH)) {
      ob->baseline_shift_value = ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_NONE ? extra : ob->baseline_shift_value + extra;
      ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_LENGTH;
      *own_shift = true;
    }
  }
  ob->ascent = ascent > 0 ? ascent : 0;
  ob->descent = descent > 0 ? descent : 0;
}

const GMARK_CSS_Computed_Style * glay__inline_span_parent(const Build * b, size_t span) {
  size_t owner = b->info[span].owner;
  return owner != SIZE_MAX ? b->elems[owner].style : b->root_style;
}

double glay__inline_span_parent_size(const Build * b, size_t span) {
  size_t owner = b->info[span].owner;
  return owner != SIZE_MAX ? b->elems[owner].size : b->root_size;
}

/* The baseline an atomic inline in a box of style `ps` is aligned by under `vertical-align: baseline` (CSS Inline 3,
   4.2.2: its parent's dominant baseline, the box it is in or the block container's), resolved. */
static GLAYINLINE_DominantBaseline atom_parent_kind(const Build * b, const GMARK_CSS_Computed_Style * ps) {
  GMARK_CSS_Flow pf = gmark_css_computed_flow(ps);
  /* (An anonymous annotation box in a column is vertical-rl with no style of its own to say so.) */
  if (b->block_flow) {
    pf.writing_mode = b->flow->writing_mode;
  }
  return glay__inline_resolved_kind(glay__inline_dominant_of(b->env, ps), &pf);
}

/* An alignment that names a baseline as layout-inline's dominant baseline kind; AUTO for the others (`baseline`, the
   edges and `middle`). */
static GLAYINLINE_DominantBaseline alignment_kind(GLAYINLINE_Alignment a) {
  switch (a) {
  case GLAYINLINE_ALIGNMENT_ALPHABETIC:
    return GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC;
  case GLAYINLINE_ALIGNMENT_IDEOGRAPHIC:
    return GLAYINLINE_DOMINANT_BASELINE_IDEOGRAPHIC;
  case GLAYINLINE_ALIGNMENT_CENTRAL:
    return GLAYINLINE_DOMINANT_BASELINE_CENTRAL;
  case GLAYINLINE_ALIGNMENT_MATHEMATICAL:
    return GLAYINLINE_DOMINANT_BASELINE_MATHEMATICAL;
  case GLAYINLINE_ALIGNMENT_HANGING:
    return GLAYINLINE_DOMINANT_BASELINE_HANGING;
  default:
    return GLAYINLINE_DOMINANT_BASELINE_AUTO;
  }
}

/* An object in a box of style `ps` (in span style `ts`, its parent's) aligned by baseline kind `named` of its parent, not its
   parent's dominant kind `k` (AUTO: it is aligned by `k`): layout-inline aligns an object by the point its ascent is
   measured from on its parent's dominant baseline, so the alignment becomes `baseline`, raised by how far the parent's
   baseline of kind `named` is above its dominant one in the parent's first face, as layout-inline reads it
   (glay__inline_baseline_height()). The object's ascent is then the caller's to measure from its own baseline of kind `named`. A
   shift to the line box's edge takes no alignment. `*own_shift` is set when it is moved. */
static GLAY_Result named_to_shift(Build * b, const GMARK_CSS_Computed_Style * ps, bool * own_shift, const GLAYINLINE_TextStyle * ts,
    GLAYINLINE_DominantBaseline k, GLAYINLINE_DominantBaseline named, GLAYINLINE_InlineObject * ob, GLAY_Error * error) {
  GMARK_CSS_Flow pf = gmark_css_computed_flow(ps);
  double hn = 0, hk = 0;
  GLAY_Result r;
  if (named == GLAYINLINE_DOMINANT_BASELINE_AUTO) {
    return GLAY_OK;
  }
  if ((r = glay__inline_baseline_height(b->a, ts, glay__inline_writing_mode(b->flow), glay__inline_text_orientation_of(&pf), named, &hn, error)) != GLAY_OK ||
      (r = glay__inline_baseline_height(b->a, ts, glay__inline_writing_mode(b->flow), glay__inline_text_orientation_of(&pf), k, &hk, error)) != GLAY_OK) {
    return r;
  }
  ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  if (ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_NONE || ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_LENGTH) {
    ob->baseline_shift_value = (ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_LENGTH ? ob->baseline_shift_value : 0) + hn - hk;
    ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_LENGTH;
    *own_shift = true;
  }
  return GLAY_OK;
}

GLAYINLINE_WrapBreak glay__inline_wrap_break(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
  const GMARK_CSS_Value * v = glay__inline_get(s, id);
  return glay__is_keyword(v, "avoid")        ? GLAYINLINE_WRAP_BREAK_AVOID
         : glay__is_keyword(v, "avoid-line") ? GLAYINLINE_WRAP_BREAK_AVOID_LINE
         : glay__is_keyword(v, "avoid-flex") ? GLAYINLINE_WRAP_BREAK_AVOID_FLEX
         : glay__is_keyword(v, "line")       ? GLAYINLINE_WRAP_BREAK_LINE
         : glay__is_keyword(v, "flex")       ? GLAYINLINE_WRAP_BREAK_FLEX
                                             : GLAYINLINE_WRAP_BREAK_AUTO;
}

/* Whether the paragraph is a table cell's whose `width` is `auto`, in which an `img` has no soft wrap opportunity before or after
   it as the min-content width is measured (Quirks Mode Standard, 3.8, GLAY_BoxHtml::img). A box in a cell is a block container
   of its own, and the property is `width` in a vertical table too, as in Firefox. */
static bool automatic_cell(const Build * b) {
  GLAY_SizeValue width;
  return !b->letter_size && glay__box_table(b->root_box)->part == GLAY_TABLE_BOX_CELL &&
         (glay_box_anonymous(b->root_box) ||
             (glay__read_size((const GMARK_CSS_Computed_Style *)glay_box_style(b->root_box), b->env->flow->width, &width, NULL) == GLAY_OK &&
                 width.kind == GLAY_SV_AUTO && !width.calc));
}

GLAY_Result glay__inline_atom_object(Build * b, const GLAY_InlineAtom * at, const GMARK_CSS_Computed_Style * ps, double psize,
    bool * own_shift, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(at->box);
  double advance, ascent = 0, descent = 0;
  AtomBox ab;
  Elem own;
  GLAY_Result r;
  memset(&own, 0, sizeof own);
  memset(&ab, 0, sizeof ab);
  /* An object's own leading is none: its line box contribution is its margin box (CSS 2 §10.8.1). */
  ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
  ts->line_height.value = 0;
  /* (A column's atomic inline laid out is its box, down and across the column, in a measure too.) */
  bool real = b->pass == 0 || (b->block_flow && b->env->columns && at->fragment);
  if (real) {
    atom_box(b, at, &ab);
    advance = ab.width;
  }
  else {
    advance = glay_unit_to_px(b->pass == 1 ? at->contribution.min_content : at->contribution.max_content);
  }
  if (!real && b->block_flow) {
    /* A contribution is its width, which in a column is across it; its length down it adds nothing to the line. */
    ascent = descent = advance / 2;
    advance = 0;
  }
  ob->advance = advance > 0 ? advance : 0;
  /* No letter-spacing follows an atomic inline: neither pinned browser adds any, though CSS Text 4, 8.2 takes a run
     of them as one character (the corpus's atomic-letter-spacing). layout-inline's unit is the object's advance and its span's
     letter spacing together, so a margin box narrower than nothing (negative margins) pulls what follows back by it. */
  ts->letter_spacing = advance < 0 ? advance : 0;
  ob->break_before = true; /* CSS Text 3, 5.1: a soft wrap opportunity before and after an atomic inline */
  ob->break_after = true;
  ob->break_keeps_glue = true; /* but not beside a WJ, ZWJ or GL character other than U+00A0 */
  ob->break_transparent = false;
  if (b->pass == 1 && glay__box_html(at->box)->img && automatic_cell(b)) {
    ob->break_before = ob->break_after = false;
    ob->break_glue = true;
  }
  /* (An anonymous replaced element's style is its pseudo-element's, whose own box's `wrap-before` and `wrap-after` are.) */
  if (!glay__inline_atom_unstyled(at->box)) {
    ob->wrap_before = glay__inline_wrap_break(s, b->env->t.wrap_before);
    ob->wrap_after = glay__inline_wrap_break(s, b->env->t.wrap_after);
  }
  ob->user = (void *)at;
  ob->alignment = ts->alignment;
  ob->baseline_shift = ts->baseline_shift;
  ob->baseline_shift_value = ts->baseline_shift_value;
  /* Its own vertical-align, a percentage of its own line height (CSS Inline 3, 4.2). */
  own.style = s;
  if (glay__inline_atom_unstyled(at->box)) {
    /* An anonymous replaced element (an image among generated content, a marker image) or table: its vertical-align is the initial
       value, baseline, whatever the style it shares says. */
    memset(&own.shift, 0, sizeof own.shift);
    own.shift.align = GLAYINLINE_ALIGNMENT_BASELINE;
    own.shift.kind = GLAYINLINE_BASELINE_SHIFT_NONE;
  }
  else {
    glay__inline_read_shift(b->env, s, &own.shift);
  }
  if (glay__inline_shift_moves(&own.shift)) {
    double size = 0;
    if ((r = glay__inline_fonts_for(b->env, s, &own.font, error)) != GLAY_OK) {
      return r;
    }
    if (!own.font) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An atomic inline whose font matches no face was generated", "font-family");
    }
    glay__inline_read_size(b->env, s, &size, b->clamped);
    own.line_height = glay__inline_used_line_height(b->env, s, own.font, size, b->clamped);
    glay__inline_shift_to(&own, psize, &ob->alignment, &ob->baseline_shift, &ob->baseline_shift_value, b->clamped);
    *own_shift = true;
  }
  if (real) {
    /* The baseline it is aligned by (CSS Inline 3, 4.2.2): its baseline of its parent's dominant kind on its parent's
       dominant baseline (`baseline`), or of the kind alignment-baseline names on its parent's of that kind. layout-inline
       aligns an object by the point its ascent is measured from, on its parent's dominant baseline, so the object is
       given that baseline of its own as that point, measured toward the line-over side (in a column the right, but the
       left in sideways-lr: glay__inline_over_right()), and a named alignment becomes `baseline` raised by how far its parent's
       baseline of that kind is above its dominant one (in the parent's first face, as layout-inline reads it:
       glay__inline_baseline_height()). A shift to the line box's edge takes no alignment. */
    GLAYINLINE_DominantBaseline k = atom_parent_kind(b, ps), named = alignment_kind(ob->alignment), want;
    double over = ab.ascent, under = ab.height - ab.ascent;
    if (named != GLAYINLINE_DOMINANT_BASELINE_AUTO && glay__inline_resolved_kind(named, b->flow) == k) {
      ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
      named = GLAYINLINE_DOMINANT_BASELINE_AUTO;
    }
    want = named != GLAYINLINE_DOMINANT_BASELINE_AUTO ? named : k;
    if (ab.set != ATOM_SET_NONE && !glay__inline_over_at_block_start(b->flow)) {
      /* Its block-start margin edge is on the line-under side (vertical-lr). */
      over = ab.height - ab.ascent;
      under = ab.ascent;
    }
    if (ab.set == ATOM_SET_NONE) {
      /* No baseline set in the line's axis (a replaced element, an orthogonal box, one with no line): synthesized from
         its margin box (Appendix A.3). */
      synthesized_baseline(want, ab.height, &over, &under);
    }
    else if (ab.set == ATOM_SET_LINE) {
      /* A set generated from a line box (CSS Align 3, 9.1): from the dominant baseline and the face of that line's root
         inline box (ab.source). layout exports its baseline of the kind its `auto` resolves to (glay__inline_export_axis()); the one
         wanted is as far from that as the face has it. */
      GMARK_CSS_Flow sf = gmark_css_computed_flow(ab.source);
      GLAYINLINE_DominantBaseline kept = glay__inline_resolved_kind(GLAYINLINE_DOMINANT_BASELINE_AUTO, &sf);
      if (want != kept) {
        GLAYINLINE_TextStyle sts;
        double hw = 0, hk = 0;
        if ((r = glay__inline_text_style(b->env, ab.source, &sts, b->clamped, error)) != GLAY_OK ||
            (r = glay__inline_baseline_height(b->a, &sts, glay__inline_writing_mode(&sf), glay__inline_text_orientation_of(&sf), want, &hw, error)) != GLAY_OK ||
            (r = glay__inline_baseline_height(b->a, &sts, glay__inline_writing_mode(&sf), glay__inline_text_orientation_of(&sf), kept, &hk, error)) != GLAY_OK) {
          return r;
        }
        over -= hw - hk;
        under += hw - hk;
      }
    }
    /* (ATOM_SET_FLAT: every baseline of its set is where `ascent` is.) */
    if ((r = named_to_shift(b, ps, own_shift, ts, k, named, ob, error)) != GLAY_OK) {
      return r;
    }
    ascent = over;
    descent = under;
  }
  /* A baseline above the margin box's top or below its bottom (negative margins): taken at an edge, the shift moving it
     back (object_extent()). */
  object_extent(own_shift, ascent, descent, ob);
  ts->inline_object = ob;
  return GLAY_OK;
}

GLAY_Result glay__inline_leader_object(Build * b, size_t span, const GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    bool * clamped, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  const GMARK_CSS_Computed_Style * s = b->info[span].style;
  const GLAY_FontEntry * fe = NULL;
  double size = ts->size, lh, asc, desc, half, kh = 0;
  GMARK_CSS_Flow sf;
  GLAY_Result r;
  if (ts->box_bounds) {
    /* In a `display: contents` element, whose text takes the bounds of the box it is in (CSS Display 3, 2.5). */
    size_t owner = b->info[span].owner;
    s = owner == SIZE_MAX ? b->root_style : b->elems[owner].style;
    glay__inline_read_size(env, s, &size, clamped);
  }
  if ((r = glay__inline_fonts_in(b, s, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A leader whose font matches no face was generated", "font-family");
  }
  lh = glay__inline_used_line_height(env, s, fe, size, clamped);
  asc = glay__font_line(fe, size, env->grid).ascent;
  desc = glay__font_line(fe, size, env->grid).descent;
  half = glay__leading_over(lh - (asc + desc), env->grid);
  sf = gmark_css_computed_flow(s);
  if ((r = glay__inline_baseline_height(env->a, ts, glay__inline_writing_mode(b->flow), glay__inline_text_orientation_of(&sf), glay__inline_resolved_kind(glay__inline_dominant_of(env, s), &sf),
           &kh, error)) != GLAY_OK) {
    return r;
  }
  memset(ob, 0, sizeof *ob);
  ob->leader = true;
  ob->alignment = ts->alignment;
  ob->baseline_shift = ts->baseline_shift;
  ob->baseline_shift_value = ts->baseline_shift_value;
  object_extent(&b->info[span].own_shift, asc + half - kh, lh - asc - half + kh, ob);
  return GLAY_OK;
}

GLAY_Result glay__inline_marker_object(Build * b, size_t span, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b->info[span].marker);
  const GLAY_FontEntry * f = NULL;
  double size = 0, lh, asc, desc, half, ascent, descent, image = 0;
  GLAY_Result r;
  for (const GLAY_Box * k = glay__inflow_first(b->info[span].marker); k; k = glay__inflow_next(k)) {
    if (glay__box_replaced(k)) {
      /* Its size does not depend on the marker's (an anonymous replaced element is sized by the default sizing
         algorithm alone, glay__replaced_size()), so no containing block size is given. */
      GLAY_ReplacedSpace sp;
      GLAY_LogicalSize used;
      memset(&sp, 0, sizeof sp);
      sp.cb_flow = gmark_css_computed_flow(s);
      if ((r = glay__replaced_size(b->env->flow, k, &sp, &used, b->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (glay_unit_to_px(used.block_size) > image) {
        image = glay_unit_to_px(used.block_size);
      }
    }
  }
  if ((r = glay__inline_fonts_in(b, s, &f, error)) != GLAY_OK) {
    return r;
  }
  if (!f) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A list marker whose font matches no face was generated", "font-family");
  }
  glay__inline_read_size(b->env, s, &size, b->clamped);
  lh = glay__inline_used_line_height(b->env, s, f, size, b->clamped);
  asc = glay__font_line(f, size, b->env->grid).ascent;
  desc = glay__font_line(f, size, b->env->grid).descent;
  half = glay__leading_over(lh - (asc + desc), b->env->grid);
  {
    /* The object is aligned by its parent's dominant baseline (CSS Inline 3, 4.2.2), which layout-inline puts on the
       line's: the extent is measured from the marker's baseline of that kind, `kh` above its alphabetic one in its first
       face as layout-inline reads the face (glay__inline_baseline_height(): the central baseline of a column of mixed or upright
       text is halfway between the face's ideographic baselines where it has them, Appendix A.2). An image in it is
       aligned by its own baseline of that kind, synthesized from its box (Appendix A.3): its bottom on the alphabetic
       one, its middle on the central one. */
    GLAYINLINE_DominantBaseline k = atom_parent_kind(b, glay__inline_span_parent(b, span));
    GMARK_CSS_Flow mf = gmark_css_computed_flow(s);
    GLAYINLINE_TextStyle own; /* the marker's text in its own style and size, which its extent is (`ts` is its span's) */
    double kh = 0, io = 0, iu = 0;
    if ((r = glay__inline_text_style(b->env, s, &own, b->clamped, error)) != GLAY_OK ||
        (r = glay__inline_baseline_height(b->a, &own, glay__inline_writing_mode(b->flow), glay__inline_text_orientation_of(&mf), k, &kh, error)) != GLAY_OK) {
      return r;
    }
    ascent = asc + half - kh;
    descent = lh - asc - half + kh;
    if (image > 0) {
      /* (The line box of the two is their union: an image on the alphabetic baseline reaches it from above, whatever
         a line height below the content area leaves of the text's.) */
      synthesized_baseline(k, image, &io, &iu);
      ascent = io > ascent ? io : ascent;
      descent = iu > descent ? iu : descent;
    }
  }
  ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
  ts->line_height.value = 0;
  ts->letter_spacing = 0;
  ts->word_spacing = 0;
  memset(ob, 0, sizeof *ob);
  ob->advance = 0;
  ob->break_before = false;
  ob->break_after = false;
  ob->break_transparent = true;
  ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  ob->baseline_shift_value = 0;
  object_extent(&b->info[span].own_shift, ascent, descent, ob);
  ts->inline_object = ob;
  return GLAY_OK;
}

void glay__inline_paragraph_made(Build * b, const GLAYINLINE_Paragraph * paragraph) {
  if (glayinline_paragraph_clamped(paragraph)) {
    *b->clamped = true;
  }
}

GLAYINLINE_Result glay__inline_lay(const Build * b, GLAYINLINE_Paragraph * paragraph, double width, GLAYINLINE_Layout * out,
    GLAYINLINE_Error * error) {
  GLAYINLINE_Result r = glayinline_paragraph_layout(paragraph, width, out, error);
  if (r == GLAYINLINE_OK && out->clamped) {
    *b->clamped = true;
  }
  return r;
}

GLAYINLINE_Result glay__inline_lay_boxes(const Build * b, GLAYINLINE_Paragraph * paragraph, const GLAYINLINE_FlowOptions * options,
    GLAYINLINE_Layout * out, GLAYINLINE_Error * error) {
  GLAYINLINE_Result r = glayinline_paragraph_layout_boxes(paragraph, options, out, error);
  if (r == GLAYINLINE_OK && out->clamped) {
    *b->clamped = true;
  }
  return r;
}

GLAY_Result glay__inline_atom_place(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  GLAY_LogicalOffset where;
  AtomBox ab;
  double left, right, top;
  if (!ob || !run->glyph_count) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline without its object", "layout-inline");
  }
  atom_box(b, at, &ab);
  /* Its glyph's position along the line is its margin box's left (or top) edge (layout-inline's object is the margin
     box; not the run's, before which a spread ruby base can put room), and the object's top is its pen position less the
     ascent it was given, or as much of it as the paragraph's grid holds (glay__inline_paragraph_made()). In a column the pen is across the column at the point layout-inline
     aligned it at, shifts and the box it is in included (GLAYINLINE_PlacedGlyph::pen_x), its ascent toward the line-over
     side (glay__inline_over_right()), and its block position is measured from the line's block-start edge. */
  left = (glay__inline_vertical_flow(b->flow) ? run->glyphs[0].y : run->glyphs[0].x) + ab.left_margin;
  if (b->flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR) {
    /* Its text is set up the column, so its glyph is at the bottom edge of the margin box. */
    const AtomMargins m = atom_margins(b, at);
    left = run->glyphs[0].y - (glay__inline_far_start(b->flow) ? m.start : m.end) - glay_unit_to_px(size.inline_size);
  }
  right = left + glay_unit_to_px(size.inline_size);
  if (glay__inline_vertical_flow(b->flow)) {
    double pen = run->glyphs[0].pen_x;
    double lo = glay__inline_over_right(b->flow) ? pen + run->ascent - ab.height : pen - run->ascent; /* its margin box's left */
    top = gmark_css_flow_block_side(b->flow, false) == GMARK_CSS_SIDE_LEFT ? lo - l->box.x
                                                                           : l->box.x + l->box.width - (lo + ab.height);
    top += ab.top_margin;
  }
  else {
    top = run->glyphs[0].pen_y - run->ascent + ab.top_margin - l->box.y;
  }
  /* In an initial letter's own paragraph, its line is where the letter's content is in its fragment (letter_content()). */
  left += b->frag_dx;
  right += b->frag_dx;
  top += b->frag_dy;
  if (!glay__inline_position(glay__inline_far_start(b->flow) ? content_px - right : left, &where.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top, &where.block_offset, b->clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline at a position that is not a number", "layout-inline");
  }
  {
    GLAY_Result r = glay_fragment_builder_add_child(line_builder, (GLAY_Fragment *)glay__mutable(at->fragment), where, error);
    if (r == GLAY_OK) {
      glay__inline_atom_used(b, at, line_builder);
    }
    return r;
  }
}

GLAY_Result glay__inline_atom_place_column(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob,
    const GLAYINLINE_Line * l, const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder,
    GLAY_Error * error) {
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  AtomMargins m = atom_margins(b, at); /* the row's: its block start is the top */
  GLAY_LogicalOffset where;
  double left, right, top, width, margin_left, margin_right;
  if (!ob || !run->glyph_count) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline without its object", "layout-inline");
  }
  margin_left = glay__inline_far_start(b->flow) ? m.end : m.start;
  margin_right = glay__inline_far_start(b->flow) ? m.start : m.end;
  width = glay_unit_to_px(size.inline_size);
  left = run->glyphs[0].pen_x + run->ascent - (margin_left + width + margin_right) + margin_left + b->frag_dx;
  right = left + width;
  top = run->glyphs[0].y + m.before - l->box.y + b->frag_dy;
  if (!glay__inline_position(glay__inline_far_start(b->flow) ? content_px - right : left, &where.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top, &where.block_offset, b->clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline at a position that is not a number", "layout-inline");
  }
  {
    GLAY_Result r = glay_fragment_builder_add_child(line_builder, (GLAY_Fragment *)glay__mutable(at->fragment), where, error);
    if (r == GLAY_OK) {
      glay__inline_atom_used(b, at, line_builder);
    }
    return r;
  }
}

GLAY_Result glay__inline_atom_on_line(Build * b, const GLAYINLINE_TextSpan * spans, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  return glay__inline_atom_place(b, &b->atoms[b->info[run->span].atom], spans[run->span].style.inline_object, l, run, content_px, line_builder,
      error);
}
