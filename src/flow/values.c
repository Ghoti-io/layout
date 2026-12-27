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
 * The flow code's readers of computed values (flow_internal.h), and the inline-axis equation of a
 * block-level box in normal flow (CSS 2 §10.3.3, with §10.4's min and max), written once for the block
 * mode and the initial containing block.
 */

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_registry.h>

#include "../core/box_table.h"
#include "flex.h"
#include "flow_internal.h"
#include "shape_outside.h"
#include "align.h"

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static GLAY_Result find(const GMARK_CSS_Registry * registry, const char * name, GMARK_CSS_Property_Id * out,
    GLAY_Error * error) {
  *out = gmark_css_registry_find_property(registry, name, strlen(name));
  if (*out == 0) {
    return fail(error, GLAY_ERR_INTERNAL, "The registry has no property block layout reads", name);
  }
  return GLAY_OK;
}

GLAY_Result glay__flow_props_init(GLAY_FlowProps * p, const GMARK_CSS_Registry * registry, GLAY_Error * error) {
  /* By ::GMARK_CSS_Side: top, right, bottom, left. */
  static const char * const margin[4] = {"margin-top", "margin-right", "margin-bottom", "margin-left"};
  static const char * const padding[4] = {"padding-top", "padding-right", "padding-bottom", "padding-left"};
  static const char * const border[4] = {"border-top-width", "border-right-width", "border-bottom-width", "border-left-width"};
  static const char * const border_style[4] = {"border-top-style", "border-right-style", "border-bottom-style", "border-left-style"};
  struct {
    const char * name;
    GMARK_CSS_Property_Id * id;
  } one[] = {
      {"display", &p->display},
      {"orphans", &p->orphans}, {"widows", &p->widows},
      {"break-before", &p->break_before},
      {"break-after", &p->break_after},
      {"break-inside", &p->break_inside},
      {"page", &p->page},
      {"margin-break", &p->margin_break},
      {"box-decoration-break", &p->box_decoration_break},
      {"math-style", &p->math_style},
      {"math-shift", &p->math_shift},
      {"content", &p->content},
      {"white-space-collapse", &p->white_space_collapse},
      {"box-sizing", &p->box_sizing},
      {"table-layout", &p->table_layout},
      {"border-spacing", &p->border_spacing},
      {"text-align-all", &p->text_align_all},
      {"caption-side", &p->caption_side},
      {"border-collapse", &p->border_collapse},
      {"alignment-baseline", &p->alignment_baseline},
      {"baseline-shift", &p->baseline_shift},
      {"counter-reset", &p->counter_reset},
      {"counter-increment", &p->counter_increment},
      {"counter-set", &p->counter_set},
      {"quotes", &p->quotes},
      {"list-style-type", &p->list_style_type},
      {"list-style-image", &p->list_style_image},
      {"list-style-position", &p->list_style_position},
      {"marker-side", &p->marker_side},
      {"width", &p->width},
      {"height", &p->height},
      {"min-width", &p->min_width},
      {"min-height", &p->min_height},
      {"max-width", &p->max_width},
      {"max-height", &p->max_height},
      {"scroll-marker-group", &p->scroll_marker_group},
      {"scroll-target-group", &p->scroll_target_group},
      {"scroll-snap-align", &p->scroll_snap_align},
      {"scroll-padding-top", &p->scroll_padding[GMARK_CSS_SIDE_TOP]},
      {"scroll-padding-right", &p->scroll_padding[GMARK_CSS_SIDE_RIGHT]},
      {"scroll-padding-bottom", &p->scroll_padding[GMARK_CSS_SIDE_BOTTOM]},
      {"scroll-padding-left", &p->scroll_padding[GMARK_CSS_SIDE_LEFT]},
      {"scroll-margin-top", &p->scroll_margin[GMARK_CSS_SIDE_TOP]},
      {"scroll-margin-right", &p->scroll_margin[GMARK_CSS_SIDE_RIGHT]},
      {"scroll-margin-bottom", &p->scroll_margin[GMARK_CSS_SIDE_BOTTOM]},
      {"scroll-margin-left", &p->scroll_margin[GMARK_CSS_SIDE_LEFT]},
      {"overflow-x", &p->overflow_x},
      {"overflow-y", &p->overflow_y},
      {"scrollbar-gutter", &p->scrollbar_gutter},
      {"scrollbar-width", &p->scrollbar_width},
      {"contain", &p->contain},
      {"content-visibility", &p->content_visibility},
      {"overlay", &p->overlay},
      {"contain-intrinsic-width", &p->contain_intrinsic_width},
      {"contain-intrinsic-height", &p->contain_intrinsic_height},
      {"container-type", &p->container_type},
      {"transform", &p->transform},
      {"translate", &p->translate},
      {"rotate", &p->rotate},
      {"scale", &p->scale},
      {"transform-origin", &p->transform_origin},
      {"transform-box", &p->transform_box},
      {"transform-style", &p->transform_style},
      {"perspective", &p->perspective},
      {"filter", &p->filter},
      {"box-shadow-offset", &p->shadow_offset},
      {"box-shadow-blur", &p->shadow_blur},
      {"box-shadow-spread", &p->shadow_spread},
      {"text-shadow", &p->text_shadow},
      {"border-image-outset", &p->border_image_outset},
      {"outline-style", &p->outline_style},
      {"outline-width", &p->outline_width},
      {"outline-offset", &p->outline_offset},
      {"backdrop-filter", &p->backdrop_filter},
      {"backface-visibility", &p->backface_visibility},
      {"will-change", &p->will_change},
      {"perspective-origin", &p->perspective_origin},
      {"offset-path", &p->offset_path},
      {"offset-distance", &p->offset_distance},
      {"offset-position", &p->offset_position},
      {"offset-anchor", &p->offset_anchor},
      {"anchor-name", &p->anchor_name},
      {"anchor-scope", &p->anchor_scope},
      {"position-anchor", &p->position_anchor},
      {"position-area", &p->position_area},
      {"position-try-order", &p->position_try_order},
      {"position-visibility", &p->position_visibility},
      {"visibility", &p->visibility},
      {"position-try-fallbacks", &p->position_try_fallbacks},
      {"offset-rotate", &p->offset_rotate},
      {"aspect-ratio", &p->aspect_ratio},
      {"frame-sizing", &p->frame_sizing},
      {"image-orientation", &p->image_orientation},
      {"image-resolution", &p->image_resolution},
      {"object-view-box", &p->object_view_box},
      {"appearance", &p->appearance},
      {"font-size", &p->font_size},
      {"continue", &p->continue_},
      {"max-lines", &p->max_lines},
      {"block-ellipsis", &p->block_ellipsis},
      {"text-overflow", &p->text_overflow},
      {"align-content", &p->align_content},
      {"flex-direction", &p->flex_direction},
      {"flex-grow", &p->flex_grow},
      {"flex-shrink", &p->flex_shrink},
      {"flex-basis", &p->flex_basis},
      {"justify-content", &p->justify_content},
      {"flex-wrap", &p->flex_wrap},
      {"flex-line-count", &p->flex_line_count},
      {"order", &p->order},
      {"grid-template-rows", &p->grid_template_rows},
      {"grid-template-columns", &p->grid_template_columns},
      {"grid-template-areas", &p->grid_template_areas},
      {"grid-auto-rows", &p->grid_auto_rows},
      {"grid-auto-columns", &p->grid_auto_columns},
      {"grid-auto-flow", &p->grid_auto_flow},
      {"grid-row-start", &p->grid_row_start},
      {"grid-row-end", &p->grid_row_end},
      {"grid-column-start", &p->grid_column_start},
      {"grid-column-end", &p->grid_column_end},
      {"fit-tolerance", &p->fit_tolerance},
      {"grid-lanes-direction", &p->grid_lanes_direction},
      {"grid-lanes-pack", &p->grid_lanes_pack},
      {"-webkit-box-orient", &p->box_orient},
      {"-webkit-box-direction", &p->box_direction},
      {"-webkit-box-pack", &p->box_pack},
      {"-webkit-box-align", &p->box_align},
      {"-webkit-box-flex", &p->box_flex},
      {"-webkit-box-ordinal-group", &p->box_ordinal_group},
      {"wrap-before", &p->wrap_before},
      {"wrap-after", &p->wrap_after},
      {"row-gap", &p->row_gap},
      {"column-gap", &p->column_gap},
      {"column-count", &p->column_count},
      {"column-width", &p->column_width},
      {"column-fill", &p->column_fill},
      {"column-span", &p->column_span},
      {"column-height", &p->column_height},
      {"column-wrap", &p->column_wrap},
      {"column-rule-style", &p->rule_style[0]},
      {"row-rule-style", &p->rule_style[1]},
      {"margin-trim", &p->margin_trim},
      {"min-intrinsic-sizing", &p->min_intrinsic_sizing},
      {"justify-self", &p->justify_self},
      {"align-self", &p->align_self},
      {"block-step-size", &p->block_step_size},
      {"wrap-flow", &p->wrap_flow},
      {"wrap-through", &p->wrap_through},
      {"flow-into", &p->flow_into},
      {"flow-from", &p->flow_from},
      {"region-fragment", &p->region_fragment},
      {"string-set", &p->string_set},
      {"copy-into", &p->copy_into},
      {"footnote-display", &p->footnote_display},
      {"footnote-policy", &p->footnote_policy},
      {"float-reference", &p->float_reference},
      {"float-defer", &p->float_defer},
      {"float-offset", &p->float_offset},
      {"block-step-insert", &p->block_step_insert},
      {"block-step-align", &p->block_step_align},
      {"block-step-round", &p->block_step_round},
      {"line-height-step", &p->line_height_step},
      {"line-grid", &p->line_grid},
      {"line-snap", &p->line_snap},
      {"box-snap", &p->box_snap},
      {"align-items", &p->align_items},
      {"justify-items", &p->justify_items},
      {"position", &p->position},
      {"clear", &p->clear},
      {"z-index", &p->z_index},
      {"opacity", &p->opacity},
      {"mix-blend-mode", &p->mix_blend_mode},
      {"isolation", &p->isolation},
      {"view-transition-name", &p->view_transition_name},
      {"clip-path", &p->clip_path},
      {"clip", &p->clip},
      {"mask-image", &p->mask_image},
      {"mask-border-source", &p->mask_border_source},
  };
  GLAY_Result r;
  memset(p, 0, sizeof *p);
  for (size_t i = 0; i < sizeof one / sizeof one[0]; i++) {
    if ((r = find(registry, one[i].name, one[i].id, error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t c = 0; c < 4; c++) {
    /* Corners: top-left, top-right, bottom-right, bottom-left. */
    static const char * const radius[4] = {"border-top-left-radius", "border-top-right-radius", "border-bottom-right-radius",
        "border-bottom-left-radius"};
    if ((r = find(registry, radius[c], &p->border_radius[c], error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t s = 0; s < 4; s++) {
    static const char * const inset[4] = {"top", "right", "bottom", "left"};
    if ((r = find(registry, inset[s], &p->inset[s], error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t s = 0; s < 4; s++) {
    static const char * const clip_margin[4] = {"overflow-clip-margin-top", "overflow-clip-margin-right",
        "overflow-clip-margin-bottom", "overflow-clip-margin-left"};
    if ((r = find(registry, clip_margin[s], &p->overflow_clip_margin[s], error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t s = 0; s < 4; s++) {
    if ((r = find(registry, margin[s], &p->margin[s], error)) != GLAY_OK ||
        (r = find(registry, padding[s], &p->padding[s], error)) != GLAY_OK ||
        (r = find(registry, border[s], &p->border_width[s], error)) != GLAY_OK ||
        (r = find(registry, border_style[s], &p->border_style[s], error)) != GLAY_OK) {
      return r;
    }
  }
  return glay__shape_props_init(&p->shape, registry, error);
}

bool glay__is_keyword(const GMARK_CSS_Value * v, const char * word) {
  size_t n = strlen(word);
  v = glay__value_single(v);
  if (!v || v->kind != GMARK_CSS_VAL_KEYWORD || !v->text.data || v->text.length != n) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char c = v->text.data[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c != word[i]) {
      return false;
    }
  }
  return true;
}

bool glay__line_clamp_container(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->continue_);
  if (glay__multicol_on(props, style)) {
    return false; /* its columns hold what it would clamp: it has no effect on them (Chromium) */
  }
  /* CSS Overflow 4, `continue`: "If the box is a block container, then it must establish an independent formatting
     context that also becomes a line-clamp container"; `-webkit-legacy` "behaves identically to collapse, except that
     it only takes effect if the specified value of the display property is -webkit-box or -webkit-inline-box and the
     value of the -webkit-box-orient property is vertical". */
  return glay__is_keyword(v, "collapse") ||
      (glay__is_keyword(v, "-webkit-legacy") && gmark_css_computed_is_vertical_webkit_box(style));
}

void glay__margin_trim(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool * start, bool * end) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->margin_trim);
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  *start = *end = false;
  /* "none | block | [ block-start || block-end ]", computed as the set of sides; `block` "Computes to block-start
     block-end". */
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "block") || glay__is_keyword(k, "block-start")) {
      *start = true;
    }
    if (glay__is_keyword(k, "block") || glay__is_keyword(k, "block-end")) {
      *end = true;
    }
  }
}

void glay__align_content(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_AlignPosition * position,
    GLAY_AlignSafety * safety) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->align_content);
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  bool last = false;
  *position = GLAY_ALIGN_NORMAL;
  *safety = GLAY_ALIGN_DEFAULT;
  /* Markup computes the value as one keyword or a list of them, `first baseline` as `baseline` and `flex-start` and
     `flex-end` as `flow-start` and `flow-end`. */
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "safe")) {
      *safety = GLAY_ALIGN_SAFE;
    }
    else if (glay__is_keyword(k, "unsafe")) {
      *safety = GLAY_ALIGN_UNSAFE;
    }
    else if (glay__is_keyword(k, "last")) {
      last = true;
    }
    else if (glay__is_keyword(k, "baseline")) {
      /* A block container in a block formatting context is in no shared alignment context, so its baseline content-
         alignment takes its fallback (3, baseline values): "align-content: baseline on a block box falls back to
         align-content/start alignment", and the fallback alignment for last baseline is "safe end (for content-
         distribution)". */
      *position = last ? GLAY_ALIGN_END : GLAY_ALIGN_START;
      if (last) {
        *safety = GLAY_ALIGN_SAFE;
      }
    }
    else if (glay__is_keyword(k, "start") || glay__is_keyword(k, "flow-start")) {
      /* flow-start "when used outside of a flex formatting context or grid lanes layout ... behaves as start". */
      *position = GLAY_ALIGN_START;
    }
    else if (glay__is_keyword(k, "end") || glay__is_keyword(k, "flow-end")) {
      *position = GLAY_ALIGN_END;
    }
    else if (glay__is_keyword(k, "center")) {
      *position = GLAY_ALIGN_CENTER;
    }
    else if (glay__is_keyword(k, "space-between") || glay__is_keyword(k, "stretch")) {
      /* The whole content is one alignment subject, so no space is distributed and the fallback alignment applies:
         space-between's is "safe flow-start", stretch's "flow-start" (3.3); start never overflows otherwise. */
      *position = GLAY_ALIGN_START;
    }
    else if (glay__is_keyword(k, "space-around") || glay__is_keyword(k, "space-evenly")) {
      /* Their fallback alignment is "safe center". */
      *position = GLAY_ALIGN_CENTER;
      *safety = GLAY_ALIGN_SAFE;
    }
  }
}

/* One `justify-self` or `justify-items` keyword list, read into the position, safety and stretch it names. */
void glay__alignment_value(const GMARK_CSS_Value * v, const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Flow * flow,
    bool block, GLAY_AlignPosition * position, GLAY_AlignSafety * safety, bool * stretch, bool * automatic) {
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  bool last = false, ltr = cb_flow->direction != GMARK_CSS_DIRECTION_RTL;
  int cb_start = glay__flow_start_side(cb_flow, block);
  bool parallel = gmark_css_flow_axis(flow, true) == gmark_css_flow_axis(cb_flow, true);
  /* The box's own start side along that axis of the containing block: its own of the same name, or for an orthogonal box
     the other. */
  int own_start = glay__flow_start_side(flow, parallel ? block : !block);
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "auto")) {
      *automatic = true;
    }
    else if (glay__is_keyword(k, "stretch")) {
      *stretch = true;
    }
    else if (glay__is_keyword(k, "safe")) {
      *safety = GLAY_ALIGN_SAFE;
    }
    else if (glay__is_keyword(k, "unsafe")) {
      *safety = GLAY_ALIGN_UNSAFE;
    }
    else if (glay__is_keyword(k, "last")) {
      last = true;
    }
    else if (glay__is_keyword(k, "baseline")) {
      /* Fallback alignment: "safe self-start (for self-alignment)" for first baseline, "safe self-end" for last. */
      *position = (own_start == cb_start) != last ? GLAY_ALIGN_START : GLAY_ALIGN_END;
      *safety = GLAY_ALIGN_SAFE;
    }
    else if (glay__is_keyword(k, "start") || glay__is_keyword(k, "flow-start")) {
      *position = GLAY_ALIGN_START;
    }
    else if (glay__is_keyword(k, "end") || glay__is_keyword(k, "flow-end")) {
      *position = GLAY_ALIGN_END;
    }
    else if (glay__is_keyword(k, "center") || glay__is_keyword(k, "anchor-center")) {
      /* `anchor-center` is `center` for a box with no default anchor box, and for one that is not absolutely positioned
         (CSS Anchor Positioning 1, "anchor-center"). */
      *position = GLAY_ALIGN_CENTER;
    }
    else if (glay__is_keyword(k, "self-start")) {
      *position = own_start == cb_start ? GLAY_ALIGN_START : GLAY_ALIGN_END;
    }
    else if (glay__is_keyword(k, "self-end")) {
      *position = own_start == cb_start ? GLAY_ALIGN_END : GLAY_ALIGN_START;
    }
    else if (glay__is_keyword(k, "left")) {
      /* The line-left edge, or the physical left, "whichever is in the appropriate axis": the line-left side is the
         inline start of a left-to-right flow in every writing mode (CSS Writing Modes 4, 6.2). */
      *position = ltr ? GLAY_ALIGN_START : GLAY_ALIGN_END;
    }
    else if (glay__is_keyword(k, "right")) {
      *position = ltr ? GLAY_ALIGN_END : GLAY_ALIGN_START;
    }
  }
}

void glay__justify_self(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Flow * flow,
    GLAY_AlignPosition * position, GLAY_AlignSafety * safety, bool * stretch) {
  bool automatic = false;
  *position = GLAY_ALIGN_NORMAL;
  *safety = GLAY_ALIGN_DEFAULT;
  *stretch = false;
  if (style) {
    glay__alignment_value(gmark_css_computed_root(style, props->justify_self), cb_flow, flow, false, position, safety, stretch,
        &automatic);
  }
  else {
    automatic = true; /* an anonymous box: its initial value */
  }
  if (automatic && parent) {
    /* "It behaves as the computed justify-items value of the parent box (minus any legacy keywords)"; with no parent,
       as normal. */
    glay__alignment_value(gmark_css_computed_root(parent, props->justify_items), cb_flow, flow, false, position, safety, stretch,
        &automatic);
  }
}

bool glay__continue_discard(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->continue_), "discard");
}

void glay__max_lines(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, uint32_t * lines, bool * automatic) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->max_lines);
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  *lines = 0;
  *automatic = false;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "auto")) {
      *automatic = true;
    }
    else if (k->kind == GMARK_CSS_VAL_INTEGER || k->kind == GMARK_CSS_VAL_NUMBER) {
      /* `<integer [1,inf]>`: markup refuses the rest. A count past what a 32-bit counter holds clamps no sooner than
         that many lines would. */
      *lines = !(k->number >= 1) ? 0 : k->number >= 4294967294.0 ? UINT32_MAX - 1 : (uint32_t)k->number;
    }
  }
}

/* A value of `text-overflow` that puts a mark: `ellipsis`, or a `<string>` that is not empty; NULL for any other. */
static const GMARK_CSS_Value * overflow_mark(const GMARK_CSS_Value * v) {
  if (glay__is_keyword(v, "ellipsis") || (v && v->kind == GMARK_CSS_VAL_STRING && v->text.length > 0)) {
    return v;
  }
  return NULL;
}

void glay__text_overflow_marks(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Value * marks[GLAY_OVERFLOW_MARK_SLOTS]) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->text_overflow);
  marks[GLAY_OVERFLOW_MARK_LEFT] = marks[GLAY_OVERFLOW_MARK_RIGHT] = marks[GLAY_OVERFLOW_MARK_END] = NULL;
  if (!v) {
    return;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count == 2) {
    /* "the first value applies to the line-left edge, and the second value applies to the line-right edge" (CSS
       Overflow 4, text-overflow). */
    marks[GLAY_OVERFLOW_MARK_LEFT] = overflow_mark(&v->children[0]);
    marks[GLAY_OVERFLOW_MARK_RIGHT] = overflow_mark(&v->children[1]);
    return;
  }
  /* "If there is one value, it applies only to the end line box edge." */
  marks[GLAY_OVERFLOW_MARK_END] = overflow_mark(glay__value_single(v));
}

const GMARK_CSS_Value * glay__value_single(const GMARK_CSS_Value * v) {
  /* A grammar of juxtaposed parts (`display`'s `<display-outside> || <display-inside>`) gives a one-part
     value as a list of one, and markup's own reader takes either form (css_compute_algo.c). */
  return v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 ? &v->children[0] : v;
}

static GLAY_Result root(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GMARK_CSS_Value ** out,
    GLAY_Error * error) {
  *out = glay__value_single(gmark_css_computed_root(style, id));
  if (!*out) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed value for a property block layout reads", NULL);
  }
  return GLAY_OK;
}

/* A function's name: markup keeps it as the value's text. */
bool glay__is_function(const GMARK_CSS_Value * v, const char * name) {
  size_t n = strlen(name);
  if (!v || v->kind != GMARK_CSS_VAL_FUNCTION || !v->text.data || v->text.length != n) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char c = v->text.data[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c != name[i]) {
      return false;
    }
  }
  return true;
}

GLAY_Result glay__read_size(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, GLAY_SizeValue * out,
    GLAY_Error * error) {
  static const struct {
    const char * word;
    GLAY_SizeValueKind kind;
  } keywords[] = {
      {"auto", GLAY_SV_AUTO},
      {"none", GLAY_SV_NONE},
      {"min-content", GLAY_SV_MIN_CONTENT},
      {"max-content", GLAY_SV_MAX_CONTENT},
      {"fit-content", GLAY_SV_FIT_CONTENT},
      {"stretch", GLAY_SV_STRETCH},
      {"contain", GLAY_SV_CONTAIN},
  };
  const GMARK_CSS_Value * v;
  GLAY_Result r = root(style, property, &v, error);
  if (r != GLAY_OK) {
    return r;
  }
  out->zoom = glay__used_zoom(style);
  out->calc = NULL;
  out->property = property;
  out->anchored = NULL;
  /* Sizing 4, 7: a calc-size() behaves as its basis "for all purposes except resolution", and a nested one as the basis
     inside it; the calculations are applied, innermost first, to the size the basis resolves to (glay__calc_size()). */
  if (gmark_css_calc_size_parts(v, NULL, NULL)) {
    const GMARK_CSS_Value * basis = NULL;
    out->calc = v;
    while (gmark_css_calc_size_parts(v, &basis, NULL) && basis) {
      v = glay__value_single(basis);
    }
    if (glay__is_keyword(v, "any")) {
      /* `any`: "an arbitrary definite size", which the calculation does not read (markup refuses `size` beside it). */
      static const GMARK_CSS_Value zero = {.kind = GMARK_CSS_VAL_ZERO};
      out->kind = GLAY_SV_LENGTH;
      out->value = &zero;
      return GLAY_OK;
    }
  }
  out->value = v;
  for (size_t i = 0; i < sizeof keywords / sizeof keywords[0]; i++) {
    if (glay__is_keyword(v, keywords[i].word)) {
      out->kind = keywords[i].kind;
      return GLAY_OK;
    }
  }
  if (v->math || v->kind == GMARK_CSS_VAL_ZERO || v->kind == GMARK_CSS_VAL_DIMENSION || v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    out->kind = GLAY_SV_LENGTH;
    return GLAY_OK;
  }
  /* The two functions of CSS Sizing 4 take one <length-percentage>, which markup keeps as the function's one child. The
     legacy spellings (-webkit-fill-available, -moz-available, -webkit-min-content and the rest) are not in markup's
     grammar, so they compute to the initial value and never arrive here. */
  if ((glay__is_function(v, "fit-content") || glay__is_function(v, "stretch")) && v->child_count == 1) {
    out->kind = glay__is_function(v, "fit-content") ? GLAY_SV_FIT_CONTENT_FN : GLAY_SV_STRETCH_FN;
    out->value = &v->children[0];
    return GLAY_OK;
  }
  if (glay__is_function(v, "anchor-size")) {
    /* CSS Anchor Positioning 1: the size of an anchor box, which the containing block resolves
       (glay__box_read_size()). */
    out->kind = GLAY_SV_LENGTH;
    return GLAY_OK;
  }
  return fail(error, GLAY_ERR_INTERNAL, "markup computed a sizing value layout does not know", NULL);
}

GLAY_Result glay__box_read_size(const GLAY_Box * box, const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property,
    GLAY_SizeValue * out, GLAY_Error * error) {
  const GLAY_Anchored * anchored = box ? (const GLAY_Anchored *)glay__box_anchored(box) : NULL;
  GLAY_Result r = glay__read_size(style, property, out, error);
  if (r == GLAY_OK) {
    out->anchored = anchored;
  }
  for (size_t i = 0; r == GLAY_OK && anchored && i < sizeof anchored->items / sizeof anchored->items[0]; i++) {
    if (anchored->items[i].property != property) {
      continue;
    }
    if (anchored->items[i].state == GLAY_ANCHORED_PX) {
      out->value = &anchored->items[i].value;
    }
    else {
      out->kind = anchored->items[i].state == GLAY_ANCHORED_NONE ? GLAY_SV_NONE : GLAY_SV_AUTO;
      out->calc = NULL;
    }
    break;
  }
  return r;
}

/* The answers the containing block kept for one calc-size(), given out in the order it asked for them. */
typedef struct {
  const GLAY_SizeValue * sv;
  size_t level, next;
} Replay;

static bool replayed_px(void * user, const GMARK_CSS_Anchor_Function * function, double * px) {
  Replay * p = (Replay *)user;
  const GLAY_Anchored * anchored = p->sv->anchored;
  (void)function;
  while (anchored && p->next < anchored->answer_count) {
    const GLAY_AnchorAnswer a = glay__anchored_answer(anchored, p->next++);
    if (a.property == p->sv->property && a.level == p->level) {
      if (a.resolved) {
        *px = a.px;
      }
      return a.resolved;
    }
  }
  return false; /* a box no containing block resolved anchors for: the fallback */
}

/* The calc-size() `depth` levels below `top` (0: `top`). */
static const GMARK_CSS_Value * calc_level(const GMARK_CSS_Value * top, size_t depth) {
  const GMARK_CSS_Value * basis = NULL;
  for (size_t i = 0; i < depth && gmark_css_calc_size_parts(top, &basis, NULL) && basis; i++) {
    top = glay__value_single(basis);
  }
  return top;
}

GLAY_Result glay__calc_size(const GLAY_SizeValue * sv, GLAY_Unit size, const GLAY_Unit * percent_basis, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  /* The calculations' lengths are computed px, unscaled (CSS Viewport 1): they are applied to the unscaled size and
     percentage basis and the result is scaled, which multiplies every length in them by the zoom and leaves `size` and a
     percentage as they were. */
  double zoom = sv->zoom, px = glay_unit_to_px(size) / zoom, basis = percent_basis ? glay_unit_to_px(*percent_basis) / zoom : 0.0;
  size_t depth = 0;
  const GMARK_CSS_Value * basis_value = NULL;
  while (gmark_css_calc_size_parts(calc_level(sv->calc, depth), &basis_value, NULL) && basis_value &&
         gmark_css_calc_size_parts(glay__value_single(basis_value), NULL, NULL)) {
    depth++;
  }
  /* `depth` is the innermost calc-size(): resolve it, then each one around it with the size the one inside gave. */
  for (size_t i = depth + 1; i-- > 0;) {
    Replay replay = {sv, i, 0};
    GMARK_CSS_Math_Env env;
    bool resolved = false;
    memset(&env, 0, sizeof env);
    env.user = &replay;
    env.anchor = replayed_px;
    env.has_percent_basis = percent_basis != NULL;
    env.percent_basis = basis;
    if (gmark_css_calc_size_resolve(calc_level(sv->calc, i), px, &env, NULL, &px, &resolved) != GMARK_CSS_OK || !resolved) {
      return fail(error, GLAY_ERR_INTERNAL, "markup could not resolve a calc-size() calculation", NULL);
    }
  }
  if (px != px) {
    px = 0.0; /* CSS Values 4, 10.9: a top-level calculation that would produce NaN produces 0 */
  }
  (void)glay_unit_from_px(px * zoom, out, clamped); /* not NaN: an infinity saturates */
  return GLAY_OK;
}

bool glay__size_is_intrinsic(GLAY_SizeValueKind kind) {
  return kind == GLAY_SV_MIN_CONTENT || kind == GLAY_SV_MAX_CONTENT || kind == GLAY_SV_FIT_CONTENT ||
      kind == GLAY_SV_FIT_CONTENT_FN;
}

bool glay__size_is_stretch(GLAY_SizeValueKind kind) {
  return kind == GLAY_SV_STRETCH || kind == GLAY_SV_STRETCH_FN || kind == GLAY_SV_CONTAIN;
}

/* The computed `display` is markup's shortest spelling (css_compute_algo.c), so one keyword names every
   pair this step builds: `block`, `flow-root`, `none`, `contents`. Every other value is named and given to its step. */
bool glay__legacy_box(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->display) : NULL;
  return v && (glay__is_keyword(v, "-webkit-box") || glay__is_keyword(v, "-webkit-inline-box"));
}

void glay__flex_direction(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool * column, bool * reverse) {
  const bool legacy = glay__legacy_box(props, style);
  const GMARK_CSS_Value * dir =
      style ? glay__value_single(gmark_css_computed_root(style, legacy ? props->box_orient : props->flex_direction)) : NULL;
  if (legacy) {
    const GMARK_CSS_Value * way = glay__value_single(gmark_css_computed_root(style, props->box_direction));
    /* `horizontal` and `vertical` are the box's own inline and block axes, whatever its writing mode (Chromium). */
    *column = dir && glay__is_keyword(dir, "vertical");
    *reverse = way && glay__is_keyword(way, "reverse");
    return;
  }
  *column = dir && (glay__is_keyword(dir, "column") || glay__is_keyword(dir, "column-reverse"));
  *reverse = dir && (glay__is_keyword(dir, "row-reverse") || glay__is_keyword(dir, "column-reverse"));
}

GLAY_Result glay__read_display(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_DisplayRead * out,
    GLAY_Error * error) {
  static const struct {
    const char * word;
    const char * feature;
    const char * step;
    GLAY_TableRole table;
  } later[] = {
      /* The legacy box, laid out as flex. A vertical one that clamps lines computes to flow-root (inline-block),
         so it never arrives here; markup computes -webkit-flex and -webkit-inline-flex to flex and inline-flex. */
      /* What box generation makes the boxes of a table of (gen_table.c). */
      {"table", NULL, "-", GLAY_TABLE_ROLE_TABLE},
      {"inline-table", NULL, "-", GLAY_TABLE_ROLE_INLINE_TABLE},
      {"table-row-group", NULL, "-", GLAY_TABLE_ROLE_ROW_GROUP},
      {"table-header-group", NULL, "-", GLAY_TABLE_ROLE_HEADER_GROUP},
      {"table-footer-group", NULL, "-", GLAY_TABLE_ROLE_FOOTER_GROUP},
      {"table-row", NULL, "-", GLAY_TABLE_ROLE_ROW},
      {"table-cell", NULL, "-", GLAY_TABLE_ROLE_CELL},
      {"table-column-group", NULL, "-", GLAY_TABLE_ROLE_COLUMN_GROUP},
      {"table-column", NULL, "-", GLAY_TABLE_ROLE_COLUMN},
      {"table-caption", NULL, "-", GLAY_TABLE_ROLE_CAPTION},
      {"math", "display: inline math", "-", GLAY_TABLE_ROLE_NONE}, /* `inline math`, which markup keeps as the one keyword */
  };
  const GMARK_CSS_Value * v;
  GLAY_Result r = root(style, props->display, &v, error);
  if (r != GLAY_OK) {
    return r;
  }
  out->feature = NULL;
  out->step = NULL;
  out->table = GLAY_TABLE_ROLE_NONE;
  out->math = out->inline_math = false;
  out->flex = false;
  out->grid = false;
  out->list_item = false;
  out->run_in = false;
  out->ruby = glay__ruby_role_of(props, style);
  if (out->ruby == GLAY_RUBY_PRINCIPAL) {
    /* CSS Ruby 1, 2.1.2: "a principal box of the required outer display type type, and an inline-level ruby container":
       a block box, or a run-in (an inline box box generation moves into the block box after it, CSS Display 3, 5),
       whose inline content is the container's (inline.c, ruby.c). A floated or positioned ruby computes to `block
       ruby`. */
    out->run_in = glay__is_keyword(&v->children[0], "run-in");
    out->kind = out->run_in ? GLAY_DISPLAY_INLINE : GLAY_DISPLAY_BLOCK;
    return GLAY_OK;
  }
  if (out->ruby != GLAY_RUBY_NONE) {
    /* CSS Ruby 1, 2.1: a ruby container (`ruby`, `inline ruby`, which markup keeps as the one keyword) and the internal
       ruby boxes are inline boxes in their parent's inline formatting context; the inline layout reads the part from
       the style (inline_ruby.c) and pairs the parts (ruby.c). */
    out->kind = GLAY_DISPLAY_INLINE;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "none")) {
    out->kind = GLAY_DISPLAY_NONE;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "block")) {
    out->kind = GLAY_DISPLAY_BLOCK;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "flow-root")) {
    out->kind = GLAY_DISPLAY_FLOW_ROOT;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "-webkit-box")) {
    /* The legacy box (Compatibility Standard): a flex container that reads its own properties (glay__legacy_box()). */
    out->kind = GLAY_DISPLAY_FLOW_ROOT;
    out->flex = true;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "-webkit-inline-box")) {
    out->kind = GLAY_DISPLAY_INLINE_BLOCK;
    out->flex = true;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "flex")) {
    /* `block flex`: a block-level flex container, which establishes a flex formatting context (CSS Flexbox 1, 3). */
    out->kind = GLAY_DISPLAY_FLOW_ROOT;
    out->flex = true;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "grid") || glay__is_keyword(v, "grid-lanes")) {
    /* `block grid`: a block-level grid container (CSS Grid 2, 5); grid lanes are one (CSS Grid 3). */
    out->kind = GLAY_DISPLAY_FLOW_ROOT;
    out->flex = out->grid = true;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "inline-flex")) {
    /* `inline flex`: an atomic inline whose inside is a flex formatting context (CSS Flexbox 1, 3); its baseline on the line is
       its first baseline (8.5). */
    out->kind = GLAY_DISPLAY_INLINE_BLOCK;
    out->flex = true;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "inline-grid") || glay__is_keyword(v, "inline-grid-lanes")) {
    /* `inline grid`: an atomic inline whose inside is a grid formatting context (CSS Grid 2, 5). */
    out->kind = GLAY_DISPLAY_INLINE_BLOCK;
    out->flex = out->grid = true;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "contents")) {
    out->kind = GLAY_DISPLAY_CONTENTS;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "inline")) {
    /* `inline flow`, which markup keeps as the one keyword. */
    out->kind = GLAY_DISPLAY_INLINE;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "inline-block")) {
    /* `inline flow-root`, which markup keeps as the one keyword (CSS Display 3, `inline-block`). */
    out->kind = GLAY_DISPLAY_INLINE_BLOCK;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "run-in")) {
    /* `run-in flow`, which markup keeps as the one keyword: an inline box, which box generation moves into the block
       box after it when there is one (CSS Display 3, 5). */
    out->kind = GLAY_DISPLAY_INLINE;
    out->run_in = true;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "list-item")) {
    /* `block flow list-item`, which markup keeps as the one keyword. */
    out->kind = GLAY_DISPLAY_BLOCK;
    out->list_item = true;
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count == 2 && glay__is_keyword(&v->children[0], "inline") &&
      glay__is_keyword(&v->children[1], "flow-root")) {
    /* The same pair in two keywords, which markup does not give, read as it would be. */
    out->kind = GLAY_DISPLAY_INLINE_BLOCK;
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count == 3 && glay__is_keyword(&v->children[0], "block") &&
      glay__is_keyword(&v->children[1], "flow-root") && glay__is_keyword(&v->children[2], "list-item")) {
    /* The other list item a block-level box can be: markup spells every other one with `list-item` in three keywords. */
    out->kind = GLAY_DISPLAY_FLOW_ROOT;
    out->list_item = true;
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count >= 2 && v->child_count <= 3 &&
      (glay__is_keyword(&v->children[0], "inline") || glay__is_keyword(&v->children[0], "run-in"))) {
    /* An inline-level outer display with a flow inside, and perhaps `list-item`: `inline flow list-item` (an inline box
       that is a list item, whose marker is inside, CSS Lists 3, 3.5), `inline flow-root list-item`, `run-in flow-root`,
       `run-in flow list-item` and `run-in flow-root list-item`. `flow` may be left out beside `list-item`. A run-in flex or
       grid container (`run-in flex`, `run-in grid`) is an atomic inline as `inline-flex` and `inline-grid` are, and goes
       where any run-in does. */
    bool root = false, item = false, other = false, inner = false, flex = false, grid = false;
    for (size_t i = 1; i < v->child_count; i++) {
      const GMARK_CSS_Value * c = &v->children[i];
      if (glay__is_keyword(c, "flow") && !inner) {
        inner = true;
      }
      else if (glay__is_keyword(c, "flow-root") && !inner) {
        inner = true;
        root = true;
      }
      else if ((glay__is_keyword(c, "flex") || glay__is_keyword(c, "grid") || glay__is_keyword(c, "grid-lanes")) && v->child_count == 2) {
        root = flex = true;
        grid = !glay__is_keyword(c, "flex");
      }
      else if (glay__is_keyword(c, "list-item") && !item) {
        item = true;
      }
      else {
        other = true;
      }
    }
    if (!other) {
      out->kind = root ? GLAY_DISPLAY_INLINE_BLOCK : GLAY_DISPLAY_INLINE;
      out->list_item = item;
      out->flex = flex;
      out->grid = grid;
      out->run_in = glay__is_keyword(&v->children[0], "run-in");
      return GLAY_OK;
    }
  }
  out->kind = GLAY_DISPLAY_REFUSED;
  for (size_t i = 0; i < sizeof later / sizeof later[0]; i++) {
    if (glay__is_keyword(v, later[i].word)) {
      out->feature = later[i].feature;
      out->step = later[i].step;
      out->table = later[i].table;
      out->math = out->inline_math = !strcmp(later[i].word, "math");
      return GLAY_OK;
    }
  }
  /* A box laid out by a script (CSS Layout API 1, 2: `layout(<ident>)` as the inside, alone or beside an outside). */
  for (size_t i = 0; i < (v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1); i++) {
    const GMARK_CSS_Value * c = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (c->kind == GMARK_CSS_VAL_FUNCTION) {
      out->feature = "display: layout() (custom layout is not implemented)";
      out->step = "out";
      return GLAY_OK;
    }
  }
  /* A pair markup keeps as two or three keywords (`inline flow-root list-item`, `block flex`). Every such value other
     than those read above has an inside a later step builds; the parts decide which step. One that names none of them
     is a value layout does not know. */
  out->feature = "display: a multi-keyword value";
  out->step = NULL;
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      const GMARK_CSS_Value * c = &v->children[i];
      if (glay__is_keyword(c, "table")) {
        out->step = "-";
        out->table = glay__is_keyword(&v->children[0], "inline") ? GLAY_TABLE_ROLE_INLINE_TABLE : GLAY_TABLE_ROLE_TABLE;
      }
      else if (glay__is_keyword(c, "math")) {
        /* MathML Core's two (markup ee8dbe8e computes `block math` on every MathML element but the root, and
           `inline math` or `block math` on that). */
        out->step = "-"; /* what box generation lays out as a formula (gen_math.c) */
        out->math = true;
        out->inline_math = glay__is_keyword(&v->children[0], "inline");
        out->feature = glay__is_keyword(&v->children[0], "inline") ? "display: inline math" : "display: block math";
      }
    }
  }
  if (!out->step) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a display layout does not know", "display");
  }
  return GLAY_OK;
}

GLAY_RubyRole glay__ruby_role_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  static const struct {
    const char * word;
    GLAY_RubyRole role;
  } roles[] = {
      {"ruby", GLAY_RUBY_CONTAINER},
      {"ruby-base", GLAY_RUBY_BASE},
      {"ruby-text", GLAY_RUBY_TEXT},
      {"ruby-base-container", GLAY_RUBY_BASE_CONTAINER},
      {"ruby-text-container", GLAY_RUBY_TEXT_CONTAINER},
  };
  const GMARK_CSS_Value * v = style ? glay__value_single(gmark_css_computed_root(style, props->display)) : NULL;
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 2 && glay__is_keyword(&v->children[1], "ruby")) {
    if (glay__is_keyword(&v->children[0], "inline")) {
      return GLAY_RUBY_CONTAINER; /* `inline ruby` in two keywords, which markup does not give, read as it would be */
    }
    if (glay__is_keyword(&v->children[0], "block") || glay__is_keyword(&v->children[0], "run-in")) {
      return GLAY_RUBY_PRINCIPAL;
    }
  }
  for (size_t i = 0; v && i < sizeof roles / sizeof roles[0]; i++) {
    if (glay__is_keyword(v, roles[i].word)) {
      return roles[i].role;
    }
  }
  return GLAY_RUBY_NONE;
}

bool glay__border_box(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->box_sizing), "border-box");
}

/* A length-percentage that must be one (padding, a border width, a margin's non-auto value). */
static GLAY_Result length_of(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, GLAY_Unit basis,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  GLAY_LengthKind kind;
  GLAY_Result r = root(style, id, &v, error);
  if (r != GLAY_OK) {
    return r;
  }
  r = glay_length_resolve(v, &basis, glay__used_zoom(style), out, &kind, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A computed padding, border width or margin is not a length", NULL);
  }
  return GLAY_OK;
}

static void logical_sides(const GMARK_CSS_Flow * flow, GMARK_CSS_Side side[4]) {
  side[0] = gmark_css_flow_inline_side(flow, false);
  side[1] = gmark_css_flow_inline_side(flow, true);
  side[2] = gmark_css_flow_block_side(flow, false);
  side[3] = gmark_css_flow_block_side(flow, true);
}

void glay__physical_edges(const GMARK_CSS_Flow * flow, GLAY_Unit inline_start, GLAY_Unit inline_end,
    GLAY_Unit block_start, GLAY_Unit block_end, GLAY_Unit out[4]) {
  out[gmark_css_flow_inline_side(flow, false)] = inline_start;
  out[gmark_css_flow_inline_side(flow, true)] = inline_end;
  out[gmark_css_flow_block_side(flow, false)] = block_start;
  out[gmark_css_flow_block_side(flow, true)] = block_end;
}

GLAY_Result glay__read_padding_border(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Edges * padding, GLAY_Edges * border, bool * clamped,
    GLAY_Error * error) {
  GMARK_CSS_Side side[4];
  GLAY_Unit pv[4], bv[4];
  GLAY_Result r;
  logical_sides(flow, side);
  for (size_t i = 0; i < 4; i++) {
    if ((r = length_of(style, props->padding[side[i]], basis, &pv[i], clamped, error)) != GLAY_OK ||
        (r = length_of(style, props->border_width[side[i]], basis, &bv[i], clamped, error)) != GLAY_OK) {
      return r;
    }
    /* Neither takes a negative value; a calculation was range-checked to 0 by the reader. */
    pv[i] = glay_unit_max_of(pv[i], glay_unit_zero());
    bv[i] = glay_unit_max_of(bv[i], glay_unit_zero());
    {
      const GMARK_CSS_Value * bs;
      if ((r = root(style, props->border_style[side[i]], &bs, error)) != GLAY_OK) {
        return r;
      }
      if (glay__is_keyword(bs, "none") || glay__is_keyword(bs, "hidden")) {
        bv[i] = glay_unit_zero();
      }
    }
  }
  padding->inline_start = pv[0];
  padding->inline_end = pv[1];
  padding->block_start = pv[2];
  padding->block_end = pv[3];
  border->inline_start = bv[0];
  border->inline_end = bv[1];
  border->block_start = bv[2];
  border->block_end = bv[3];
  return GLAY_OK;
}

static GLAY_Result read_margins(const GLAY_FlowProps * props, const GLAY_Anchored * anchored,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Margin * is, GLAY_Margin * ie,
    GLAY_Margin * bs, GLAY_Margin * be, bool * clamped, GLAY_Error * error) {
  GMARK_CSS_Side side[4];
  GLAY_Margin * out[4] = {is, ie, bs, be};
  logical_sides(flow, side);
  for (size_t i = 0; i < 4; i++) {
    const GMARK_CSS_Value * v;
    GLAY_Result r = root(style, props->margin[side[i]], &v, error);
    size_t k = 0;
    if (r != GLAY_OK) {
      return r;
    }
    while (anchored && k < sizeof anchored->items / sizeof anchored->items[0] &&
           anchored->items[k].property != props->margin[side[i]]) {
      k++;
    }
    if (anchored && k < sizeof anchored->items / sizeof anchored->items[0]) {
      out[i]->is_auto = false;
      out[i]->value = glay_unit_zero(); /* invalid at computed-value time: the initial value */
      if (anchored->items[k].state == GLAY_ANCHORED_PX) {
        GLAY_LengthKind kind;
        if ((r = glay_length_resolve(&anchored->items[k].value, &basis, glay__used_zoom(style),
                 &out[i]->value, &kind, clamped, error)) != GLAY_OK) {
          return r;
        }
      }
      continue;
    }
    out[i]->is_auto = glay__is_keyword(v, "auto");
    out[i]->value = glay_unit_zero();
    if (!out[i]->is_auto && (r = length_of(style, props->margin[side[i]], basis, &out[i]->value, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__read_margins(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Margin * is, GLAY_Margin * ie, GLAY_Margin * bs, GLAY_Margin * be,
    bool * clamped, GLAY_Error * error) {
  return read_margins(props, NULL, style, flow, basis, is, ie, bs, be, clamped, error);
}

GLAY_Result glay__box_read_margins(const GLAY_FlowProps * props, const GLAY_Box * box,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Margin * is, GLAY_Margin * ie,
    GLAY_Margin * bs, GLAY_Margin * be, bool * clamped, GLAY_Error * error) {
  return read_margins(props, box ? (const GLAY_Anchored *)glay__box_anchored(box) : NULL, style, flow, basis, is, ie, bs, be,
      clamped, error);
}

GMARK_CSS_Property_Id glay__axis_property(const GLAY_FlowProps * props, const GMARK_CSS_Flow * flow, bool inline_axis,
    int which) {
  bool horizontal = gmark_css_flow_axis(flow, inline_axis) == GMARK_CSS_AXIS_HORIZONTAL;
  switch (which) {
  case 0: return horizontal ? props->width : props->height;
  case 1: return horizontal ? props->min_width : props->min_height;
  default: return horizontal ? props->max_width : props->max_height;
  }
}

/* ---- the sizing properties of one axis ---- */

/* What one sizing property says, as a border-box size: `has` false for its initial value (`auto`, `none`, and a min
   size's `auto`, which for a block-level box is 0). */
typedef struct Limit {
  bool has;
  GLAY_Unit value;
  const GLAY_SizeValue * calc; /* a preferred size: a calc-size() whose basis is automatic here, applied to the automatic
                                  size the caller finds (calc_auto()) */
} Limit;

/* What one axis's sizing properties resolve against. */
typedef struct Axis {
  const GLAY_Size * basis;      /* what a percentage resolves against: indefinite where there is none (CSS 2 §10.5, §10.7,
                                   and the cyclic case of CSS Sizing 3, 5.2.1) */
  GLAY_Size available;          /* what stretch-fit sizing fits the margin box into (CSS Sizing 3, "stretch-fit size"):
                                   definite, a min-content or max-content constraint, or indefinite */
  GLAY_Size fitted;             /* definite: what the keyword `fit-content` fits it into instead */
  GLAY_Unit joined;             /* what glay__stretch_room() adds to a definite one for the keywords `stretch` and `contain`: an
                                   automatic size and `fit-content` fit the margin box with all its margins */
  GLAY_Unit pb;                 /* the padding and border in the axis */
  GLAY_Unit margins;            /* the two margins in the axis, `auto` as zero */
  bool border_box;              /* `box-sizing: border-box` */
  const GLAY_Intrinsic * sizes; /* the box's min-content and max-content sizes, NULL when not measured */
  bool needed;                  /* a value read `sizes` while it was NULL */
  bool * clamped;
  bool compressed_percent; /* a cyclic percentage of the preferred size is taken against zero */
} Axis;

/* A content box is never negative (CSS Sizing 3: "the content box size is floored at zero"), so a border box is never
   below the padding and border. */
static GLAY_Unit border_of_content(const Axis * x, GLAY_Unit content) {
  return glay_unit_add(glay_unit_max_of(content, glay_unit_zero()), x->pb, x->clamped);
}

/* The stretch-fit size into `outer`: the border box whose margin box is `outer`, `auto` margins as zero (CSS Sizing 3
   and 4: stretch fits the margin box). */
static GLAY_Unit stretch_fit(const Axis * x, GLAY_Unit outer) {
  return border_of_content(x, glay_unit_sub(glay_unit_sub(outer, x->margins, x->clamped), x->pb, x->clamped));
}

GLAY_Size glay__stretch_room(const GLAY_Size * room, const GMARK_CSS_Flow * flow, bool inline_axis, GLAY_Unit start, GLAY_Unit end,
    uint8_t joined, bool * clamped) {
  GLAY_Size out = *room;
  const GMARK_CSS_Side s = inline_axis ? gmark_css_flow_inline_side(flow, false) : gmark_css_flow_block_side(flow, false);
  const GMARK_CSS_Side e = inline_axis ? gmark_css_flow_inline_side(flow, true) : gmark_css_flow_block_side(flow, true);
  if (out.kind == GLAY_SIZE_DEFINITE && (joined & (1u << s))) {
    out.value = glay_unit_add(out.value, start, clamped);
  }
  if (out.kind == GLAY_SIZE_DEFINITE && (joined & (1u << e))) {
    out.value = glay_unit_add(out.value, end, clamped);
  }
  return out;
}

/* What the margins on the sides in `joined` come to in the inline axis of `flow` (Axis's `joined`). */
static GLAY_Unit joined_inline(const GMARK_CSS_Flow * flow, GLAY_Unit start, GLAY_Unit end, uint8_t joined, bool * clamped) {
  GLAY_Size none;
  none.kind = GLAY_SIZE_DEFINITE;
  none.value = glay_unit_zero();
  return glay__stretch_room(&none, flow, true, start, end, joined, clamped).value;
}

/* A length-percentage against `basis` (NULL: none), `*resolved` false when it needs one it does not have. */
static GLAY_Result resolve_lp(const GMARK_CSS_Value * v, const GLAY_Unit * basis, double zoom, GLAY_Unit * out, bool * resolved,
    bool * clamped, GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r = glay_length_resolve(v, basis, zoom, out, &kind, clamped, error);
  *resolved = false;
  if (r != GLAY_OK) {
    return r;
  }
  if (kind == GLAY_LENGTH_NEEDS_BASIS) {
    return GLAY_OK;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A sizing length-percentage is not a length", NULL);
  }
  *resolved = true;
  return GLAY_OK;
}

static const GLAY_Unit * basis_of(const GLAY_Size * s) {
  return s && s->kind == GLAY_SIZE_DEFINITE ? &s->value : NULL;
}

/* The box's intrinsic sizes, or NULL having noted that they are needed. */
static const GLAY_Intrinsic * sizes_of(Axis * x) {
  if (!x->sizes) {
    x->needed = true;
  }
  return x->sizes;
}

/* fit-content into `room` (CSS Sizing 3: min(max-content, max(min-content, stretch-fit))): a definite room is fitted
   into as stretch-fit sizing does; a min-content or max-content constraint gives that size. */
static bool fit(Axis * x, GLAY_Size room, GLAY_Unit * out) {
  const GLAY_Intrinsic * s = sizes_of(x);
  if (!s) {
    return false;
  }
  if (room.kind == GLAY_SIZE_DEFINITE) {
    room.value = stretch_fit(x, room.value);
  }
  *out = glay_fit_content(s->min_content, s->max_content, room);
  return true;
}

/* One sizing property's basis (`which`: 0 the preferred size, 1 the min, 2 the max) in the axis: the property itself when it
   is not a calc-size(). */
static GLAY_Result limit_basis(Axis * x, const GLAY_SizeValue * sv, int which, Limit * out, GLAY_Error * error) {
  const GLAY_Intrinsic * s;
  GLAY_Unit v;
  bool resolved;
  GLAY_Result r;
  out->has = false;
  out->value = glay_unit_zero();
  switch (sv->kind) {
  case GLAY_SV_LENGTH:
    if ((r = resolve_lp(sv->value, basis_of(x->basis), sv->zoom, &v, &resolved, x->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!resolved) {
      /* No basis: a preferred size behaves as `auto` and a max size as `none` (CSS 2 §10.5, §10.7; CSS Sizing 3, 5.2.1
         for the cyclic case); a min size is 0 under §10.7, and resolves against zero in the cyclic case, which for a
         min size is the same unless a length is added to the percentage, so it is resolved against zero. */
      GLAY_Unit zero = glay_unit_zero();
      if (which != 1 && !(which == 0 && x->compressed_percent)) {
        return GLAY_OK;
      }
      if ((r = resolve_lp(sv->value, &zero, sv->zoom, &v, &resolved, x->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    out->value = x->border_box ? glay_unit_max_of(v, x->pb) : border_of_content(x, v);
    out->has = true;
    return GLAY_OK;
  case GLAY_SV_MIN_CONTENT:
  case GLAY_SV_MAX_CONTENT:
    if ((s = sizes_of(x)) != NULL) {
      out->value = sv->kind == GLAY_SV_MIN_CONTENT ? s->min_content : s->max_content;
      out->has = true;
    }
    return GLAY_OK;
  case GLAY_SV_FIT_CONTENT:
    out->has = fit(x, x->fitted.kind == GLAY_SIZE_DEFINITE ? x->fitted : x->available, &out->value);
    return GLAY_OK;
  case GLAY_SV_FIT_CONTENT_FN:
    if ((r = resolve_lp(sv->value, basis_of(x->basis), sv->zoom, &v, &resolved, x->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (resolved) {
      /* CSS Sizing 4: the fit-content formula with the available space replaced by stretch(L), which fits the margin
         box to L. */
      GLAY_Size room;
      room.kind = GLAY_SIZE_DEFINITE;
      room.value = v;
      out->has = fit(x, room, &out->value);
      return GLAY_OK;
    }
    /* CSS Sizing 4, cyclic percentage contributions: an argument that would resolve to the property's initial value
       makes a max size max-content, a min size min-content, and a preferred size fit-content. */
    if (which == 0) {
      out->has = fit(x, x->available, &out->value);
    }
    else if ((s = sizes_of(x)) != NULL) {
      out->value = which == 1 ? s->min_content : s->max_content;
      out->has = true;
    }
    return GLAY_OK;
  case GLAY_SV_STRETCH:
  case GLAY_SV_CONTAIN:
    /* CSS Sizing 3: with no definite available space (a min-content or max-content constraint, which is how an
       intrinsic contribution is found), stretch behaves as the property's initial value. `contain` is the stretch-fit
       size here; with a preferred aspect ratio the caller reduces a preferred size to contain-fit (contain_inline()).
       CSS Sizing 4 gives `contain` as a min or max size no ratio to fit, so it is stretch there. */
    if (x->available.kind == GLAY_SIZE_DEFINITE) {
      out->value = stretch_fit(x, glay_unit_add(x->available.value, x->joined, x->clamped));
      out->has = true;
    }
    return GLAY_OK;
  case GLAY_SV_STRETCH_FN:
    if ((r = resolve_lp(sv->value, basis_of(x->basis), sv->zoom, &v, &resolved, x->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (resolved) {
      out->value = stretch_fit(x, v);
      out->has = true;
    }
    return GLAY_OK;
  default:
    /* auto, none, and a refused value, which box generation reported and which reads as the initial value. */
    return GLAY_OK;
  }
}

/* A border box `in` put through `sv`'s calc-size() (CSS Sizing 4, 7.2): `size` is in the property's box-sizing terms, and
   the content box of the result is floored at zero. */
static GLAY_Result calc_border_box(Axis * x, const GLAY_SizeValue * sv, GLAY_Unit in, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_Unit size = x->border_box ? in : glay_unit_sub(in, x->pb, x->clamped), v;
  GLAY_Result r = glay__calc_size(sv, size, basis_of(x->basis), &v, x->clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  *out = x->border_box ? glay_unit_max_of(v, x->pb) : border_of_content(x, v);
  return GLAY_OK;
}

/* One sizing property (`which`: 0 the preferred size, 1 the min, 2 the max) in the axis, as a border box. */
static GLAY_Result limit(Axis * x, const GLAY_SizeValue * sv, int which, Limit * out, GLAY_Error * error) {
  GLAY_Result r = limit_basis(x, sv, which, out, error);
  out->calc = NULL;
  if (r != GLAY_OK || !sv->calc) {
    return r;
  }
  if (!out->has) {
    if (x->needed) {
      return GLAY_OK; /* the caller measures and asks again */
    }
    if (which == 1) {
      /* A min size whose basis is automatic: the automatic minimum size, which is zero for the boxes sized here. */
      out->has = true;
      out->value = x->pb;
    }
    else {
      /* A preferred size whose basis behaves as `auto` (`auto` itself, a percentage of an indefinite basis, stretch
         with no definite room) is the automatic size the caller finds, put through the calculation (calc_auto(), the
         one reader of `calc`, which reads only the preferred size's); a max whose basis behaves as `none` is none. */
      out->calc = sv;
      return GLAY_OK;
    }
  }
  return calc_border_box(x, sv, out->value, &out->value, error);
}

/* The preferred size `lim` where it is automatic: the automatic border box `automatic`, put through a calc-size() whose
   basis that is. */
static GLAY_Result calc_auto(Axis * x, const Limit * lim, GLAY_Unit automatic, GLAY_Unit * out, GLAY_Error * error) {
  if (!lim->calc) {
    *out = automatic;
    return GLAY_OK;
  }
  return calc_border_box(x, lim->calc, automatic, out, error);
}

/* The three sizing properties of one axis. */
static GLAY_Result limits(Axis * x, const GLAY_SizeValue sv[3], Limit out[3], GLAY_Error * error) {
  GLAY_Result r;
  for (int i = 0; i < 3; i++) {
    if ((r = limit(x, &sv[i], i, &out[i], error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* CSS 2 §10.4 and §10.7: the max, then the min, which wins a conflict. */
static GLAY_Unit clamp_size(GLAY_Unit v, const Limit lim[3]) {
  if (lim[2].has) {
    v = glay_unit_min_of(v, lim[2].value);
  }
  if (lim[1].has) {
    v = glay_unit_max_of(v, lim[1].value);
  }
  return v;
}

static GLAY_Result read_axis_sizes(const GLAY_FlowProps * props, const GLAY_Box * box,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, bool inline_axis, GLAY_SizeValue sv[3],
    GLAY_Error * error) {
  GLAY_Result r;
  for (int i = 0; i < 3; i++) {
    if ((r = glay__box_read_size(box, style, glay__axis_property(props, flow, inline_axis, i), &sv[i], error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Whether a sizing value is extrinsic: CSS Sizing 3, 5: "Extrinsic sizing determines sizes based on the context of an
   element, without regard for its contents", which a length-percentage and stretch-fit sizing do. */
static bool extrinsic(const GLAY_SizeValue * sv) {
  return sv->kind == GLAY_SV_LENGTH || glay__size_is_stretch(sv->kind);
}

/* CSS Sizing 4, min-intrinsic-sizing: whether the box's min-content contribution in an axis is "compressed":
   `zero-if-scroll` "if it is a scroll container in that axis", `zero-if-extrinsic` "if has an extrinsic preferred or
   maximum size" (`sv`, its preferred, min and max sizes in that axis). */
static bool compressed(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_SizeValue sv[3]) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->min_intrinsic_sizing);
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "zero-if-extrinsic") && (extrinsic(&sv[0]) || extrinsic(&sv[2]))) {
      return true;
    }
    if (glay__is_keyword(k, "zero-if-scroll") && glay__overflow_scrolls(props, style)) {
      /* A scroll container is one in both axes: beside a scrolling axis, visible is used as auto and clip as hidden
         (CSS Overflow 3, 3.1). */
      return true;
    }
  }
  return false;
}

static GLAY_Unit block_pb(const GLAY_Edges * padding, const GLAY_Edges * border, bool * clamped);

/* A length of a min or max size (`sv`), as a content-box size; false for anything else, a percentage included (its basis
   is an inline size being found, indefinite). */
static GLAY_Result content_length(const GLAY_SizeValue * sv, bool border_box, GLAY_Unit pb, bool * has, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r;
  *has = false;
  if (sv->kind != GLAY_SV_LENGTH) {
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(sv->value, NULL, sv->zoom, out, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind == GLAY_LENGTH_RESOLVED) {
    *has = true;
    if (sv->calc && (r = glay__calc_size(sv, *out, NULL, out, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (border_box) {
      *out = glay_unit_sub(*out, pb, clamped);
    }
    *out = glay_unit_max_of(*out, glay_unit_zero());
  }
  return GLAY_OK;
}

GLAY_Result glay__orthogonal_compressed(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * own, bool * compress, GLAY_Unit * empty, bool * clamped, GLAY_Error * error) {
  GLAY_SizeValue sv[3];
  GLAY_Edges padding, border;
  GLAY_Unit pb, content = glay_unit_zero(), v;
  GLAY_LengthKind kind;
  bool has, border_box = glay__border_box(props, style);
  GLAY_Result r;
  *compress = false;
  if ((r = read_axis_sizes(props, NULL, style, own, false, sv, error)) != GLAY_OK) {
    return r;
  }
  if (!compressed(props, style, sv)) {
    return GLAY_OK;
  }
  for (int i = 0; i < 3; i++) {
    /* The sizing constraints of explicit min-content, max-content and fit-content values are the content's, which the
       box's layout gives: not compressed. */
    if (glay__size_is_intrinsic(sv[i].kind)) {
      return GLAY_OK;
    }
  }
  if (sv[0].kind == GLAY_SV_LENGTH) {
    /* A length is the box's size, empty or not; a percentage of the inline size being found is automatic. */
    if ((r = glay_length_resolve(sv[0].value, NULL, sv[0].zoom, &v, &kind, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (kind == GLAY_LENGTH_RESOLVED) {
      return GLAY_OK;
    }
  }
  if ((r = glay__read_padding_border(props, style, own, glay_unit_zero(), &padding, &border, clamped, error)) != GLAY_OK) {
    return r;
  }
  pb = block_pb(&padding, &border, clamped);
  if (sv[0].calc) {
    /* The empty box's automatic size, put through a calc-size() whose basis is automatic. */
    if ((r = glay__calc_size(&sv[0], border_box ? pb : content, NULL, &v, clamped, error)) != GLAY_OK) {
      return r;
    }
    content = glay_unit_max_of(border_box ? glay_unit_sub(v, pb, clamped) : v, glay_unit_zero());
  }
  if ((r = content_length(&sv[2], border_box, pb, &has, &v, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (has) {
    content = glay_unit_min_of(content, v);
  }
  if ((r = content_length(&sv[1], border_box, pb, &has, &v, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (has) {
    content = glay_unit_max_of(content, v);
  }
  *compress = true;
  *empty = glay_unit_add(content, pb, clamped);
  return GLAY_OK;
}

static GLAY_Unit inline_pb(const GLAY_Edges * padding, const GLAY_Edges * border, bool * clamped) {
  return glay_unit_add(glay_unit_add(padding->inline_start, padding->inline_end, clamped),
      glay_unit_add(border->inline_start, border->inline_end, clamped), clamped);
}

/* What a preferred aspect ratio carries from the block axis to the inline one: the size a definite block size gives, and
   where the block size is not definite, the definite min and max sizes of the block axis. Border boxes. */
typedef struct Transfer {
  Limit size;
  Limit min;
  Limit max;
} Transfer;

/* CSS Sizing 4, 5.1, 5.2 and 5.4: a box with a preferred aspect ratio whose inline size is automatic takes it from a definite
   block size through the ratio (the content boxes, or the border boxes for a `<ratio>` alone under border-box sizing),
   and one whose block size is not definite has its block-axis min and max sizes transferred. The
   block size is the box's preferred block size clamped by its min and max; only a length, or a percentage of a definite
   `block_basis`, is definite here (an intrinsic keyword or `stretch` in the block axis needs the box laid out, and is
   treated as automatic). `*out` is empty when there is no ratio. `flow` names the box's own
   axes; `pb_inline` and `pb_block` are its padding and border in each. An atomic initial letter's automatic block size
   (`letter_block`, its border box's; NULL or indefinite: none) is definite (CSS Inline 3, Sizing the Initial Letter
   Box), and stands for an automatic preferred size. */
static GLAY_Result ratio_transfer(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, const GLAY_Size * block_basis, const GLAY_Size * block_avail, GLAY_Unit block_margins,
    const GLAY_Size * letter_block, GLAY_Unit pb_inline, GLAY_Unit pb_block, Transfer * out, bool * clamped, GLAY_Error * error) {
  GLAY_Ratio ratio;
  bool ratio_border = false;
  GLAY_SizeValue sv[3];
  Limit lim[3];
  Axis x;
  Limit * to[3];
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (!glay__aspect_ratio(props, style, flow, &ratio, &ratio_border)) {
    return GLAY_OK;
  }
  if ((r = read_axis_sizes(props, box, style, flow, false, sv, error)) != GLAY_OK) {
    return r;
  }
  if (sv[0].kind != GLAY_SV_LENGTH && sv[0].kind != GLAY_SV_AUTO) {
    letter_block = NULL; /* a keyword is not an automatic size, which alone the letter's stands for */
  }
  for (int i = 0; i < 3; i++) {
    /* A stretch-fit size is definite where its room is (CSS Sizing 3, "Stretch-fit Sizing"). */
    if (sv[i].kind != GLAY_SV_LENGTH && sv[i].kind != GLAY_SV_STRETCH && sv[i].kind != GLAY_SV_STRETCH_FN) {
      memset(&sv[i], 0, sizeof sv[i]);
      sv[i].kind = i == 2 ? GLAY_SV_NONE : GLAY_SV_AUTO;
    }
  }
  memset(&x, 0, sizeof x);
  x.basis = block_basis;
  if (block_avail) {
    x.available = *block_avail;
  }
  else {
    x.available.kind = GLAY_SIZE_INDEFINITE;
  }
  x.margins = block_margins;
  x.pb = pb_block;
  x.border_box = glay__border_box(props, style);
  x.clamped = clamped;
  if ((r = limits(&x, sv, lim, error)) != GLAY_OK) {
    return r;
  }
  if (!lim[0].has && letter_block && letter_block->kind == GLAY_SIZE_DEFINITE) {
    /* An automatic preferred size, or a percentage of an indefinite basis, which is one (CSS 2 §10.5). */
    lim[0].has = true;
    lim[0].value = glay_unit_max_of(letter_block->value, pb_block);
  }
  if (lim[0].has) {
    lim[0].value = clamp_size(lim[0].value, lim);
    lim[1].has = lim[2].has = false;
  }
  to[0] = &out->size;
  to[1] = &out->min;
  to[2] = &out->max;
  for (int i = 0; i < 3; i++) {
    if (!lim[i].has) {
      continue;
    }
    to[i]->has = true;
    if (ratio_border) {
      to[i]->value = glay_unit_max_of(glay_unit_mul_div(lim[i].value, ratio.w, ratio.h, GLAY_ROUND_ZERO, clamped), pb_inline);
    }
    else {
      to[i]->value = glay_unit_add(
          glay_unit_mul_div(glay_unit_sub(lim[i].value, pb_block, clamped), ratio.w, ratio.h, GLAY_ROUND_ZERO, clamped),
          pb_inline, clamped);
    }
  }
  return GLAY_OK;
}

/* Whether the box is a scroll container in its own inline axis. */
static bool scrolls_inline(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  return glay__scroll_overflow(props, style, &flow, true);
}

/* A limit a content keyword gives, held to the transferred minimum and maximum (either NULL). */
static void hold_indefinite(Limit * lim, const GLAY_Unit * min, const GLAY_Unit * max) {
  if (max) {
    lim->value = glay_unit_min_of(lim->value, *max);
  }
  if (min) {
    lim->value = glay_unit_max_of(lim->value, *min);
  }
}

/* The limits of the inline axis with what the ratio adds to them, for a preferred size that is not definite: an automatic or
   content-based one. CSS Sizing 4, 5.4: the constraints are "applied to any indefinite minimum, maximum, or preferred size in
   the other axis"; the transferred minimum is "capped by any definite preferred or maximum size in the destination axis", and
   the transferred maximum "floored by any definite preferred or minimum size in the destination axis as well as by the
   transferred minimum". A content keyword is indefinite (CSS Sizing 3, 2.1), so as a minimum or a maximum it is held by
   what is transferred, and neither caps nor floors it. 5.3: where the size came through the ratio (`through`), the automatic
   minimum size of a box that is not a scroll container in that axis is "its min-content size capped by its maximum size",
   the max size property's and not the transferred one. It is what a calc-size() with the basis `auto` calculates with. */
static GLAY_Result ratio_limits(Axis * x, const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_SizeValue sv[3], const Transfer * t, bool through, Limit lim[3], GLAY_Error * error) {
  const Limit own_max = lim[2];
  const bool keyword[3] = {false, lim[1].has && glay__size_is_intrinsic(sv[1].kind),
      lim[2].has && glay__size_is_intrinsic(sv[2].kind)};
  GLAY_Unit min = t->min.value, max = t->max.value;
  if (t->min.has && lim[2].has && !keyword[2]) {
    min = glay_unit_min_of(min, lim[2].value);
  }
  if (t->max.has && lim[1].has && !keyword[1]) {
    max = glay_unit_max_of(max, lim[1].value);
  }
  if (t->max.has && t->min.has) {
    max = glay_unit_max_of(max, min);
  }
  for (int i = 1; i < 3; i++) {
    if (keyword[i]) {
      hold_indefinite(&lim[i], t->min.has ? &min : NULL, t->max.has ? &max : NULL);
    }
  }
  if (t->max.has) {
    lim[2].value = lim[2].has ? glay_unit_min_of(lim[2].value, max) : max;
    lim[2].has = true;
  }
  if (t->min.has) {
    lim[1].value = lim[1].has ? glay_unit_max_of(lim[1].value, min) : min;
    lim[1].has = true;
  }
  if (through && sv[1].kind == GLAY_SV_AUTO && !scrolls_inline(props, style)) {
    const GLAY_Intrinsic * s = sizes_of(x);
    if (s) {
      GLAY_Unit v = own_max.has ? glay_unit_min_of(s->min_content, own_max.value) : s->min_content;
      if (sv[1].calc) {
        /* (limit() put a minimum of zero through it) */
        GLAY_Result r = calc_border_box(x, &sv[1], v, &v, error);
        if (r != GLAY_OK) {
          return r;
        }
        lim[1].has = t->min.has;
        lim[1].value = min;
      }
      lim[1].value = lim[1].has ? glay_unit_max_of(lim[1].value, v) : v;
      lim[1].has = true;
    }
  }
  return GLAY_OK;
}

/* limits(), with the content keywords of a box whose ratio gives its inline size (`t->size`) reading that size: it is the
   box's content-based size in the ratio-dependent axis, as it is a replaced element's (CSS Sizing 4, 5.2). */
static GLAY_Result ratio_axis(Axis * x, const GLAY_SizeValue sv[3], const Transfer * t, Limit lim[3], GLAY_Error * error) {
  const GLAY_Intrinsic * own = x->sizes;
  GLAY_Intrinsic carried;
  GLAY_Result r;
  if (t->size.has) {
    carried.min_content = carried.max_content = t->size.value;
    x->sizes = &carried;
  }
  r = limits(x, sv, lim, error);
  x->sizes = own;
  return r;
}

/* Whether a preferred size is one that the ratio's limits hold: automatic (a percentage of no basis is), or content-based. */
static bool ratio_held(const GLAY_SizeValue * preferred, const Limit * lim) {
  return !lim->has || glay__size_is_intrinsic(preferred->kind);
}

static GLAY_Unit block_pb(const GLAY_Edges * padding, const GLAY_Edges * border, bool * clamped) {
  return glay_unit_add(glay_unit_add(padding->block_start, padding->block_end, clamped),
      glay_unit_add(border->block_start, border->block_end, clamped), clamped);
}

/* CSS Sizing 4, 7.1: an inline size of `contain` on a box with a preferred aspect ratio is contain-fit sizing, the largest
   size with the ratio inside the containing block (`block_avail`, the block size its content box offers; indefinite, an
   infinite side), each side first held to the box's max size. The inline side is `stretch` (the stretch-fit size,
   `*inline_bb`, a border box, already held to the inline max by the caller's clamp); this reduces it to what the block
   side allows through the ratio. `margins` are the block-axis margins, `auto` as zero. */
static GLAY_Result contain_inline(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, const GLAY_Size * block_basis, const GLAY_Size * block_avail, GLAY_Unit margins,
    GLAY_Unit pb_inline, GLAY_Unit pb_block, GLAY_Unit * inline_bb, bool * clamped, GLAY_Error * error) {
  GLAY_Ratio ratio;
  bool ratio_border = false;
  GLAY_SizeValue sv[3];
  Limit lim[3];
  Axis x;
  GLAY_Unit target, inl;
  GLAY_Result r;
  if (!glay__aspect_ratio(props, style, flow, &ratio, &ratio_border)) {
    return GLAY_OK; /* no ratio: `contain` is stretch-fit sizing */
  }
  if ((r = read_axis_sizes(props, box, style, flow, false, sv, error)) != GLAY_OK) {
    return r;
  }
  memset(&x, 0, sizeof x);
  x.basis = block_basis;
  x.available.kind = GLAY_SIZE_INDEFINITE;
  x.pb = pb_block;
  x.border_box = glay__border_box(props, style);
  x.clamped = clamped;
  /* Only the block max bounds the target; a max the box cannot resolve here (an intrinsic keyword) is none. */
  if (sv[2].kind != GLAY_SV_LENGTH) {
    sv[2].kind = GLAY_SV_NONE;
  }
  if ((r = limit(&x, &sv[2], 2, &lim[2], error)) != GLAY_OK) {
    return r;
  }
  if (block_avail && block_avail->kind == GLAY_SIZE_DEFINITE) {
    target = glay_unit_max_of(glay_unit_sub(block_avail->value, margins, clamped), pb_block);
    if (lim[2].has) {
      target = glay_unit_min_of(target, lim[2].value);
    }
  }
  else if (lim[2].has) {
    target = lim[2].value;
  }
  else {
    return GLAY_OK; /* an infinite block side: the inline side's stretch-fit size is the fit */
  }
  if (ratio_border) {
    inl = glay_unit_max_of(glay_unit_mul_div(target, ratio.w, ratio.h, GLAY_ROUND_ZERO, clamped), pb_inline);
  }
  else {
    inl = glay_unit_add(
        glay_unit_mul_div(glay_unit_sub(target, pb_block, clamped), ratio.w, ratio.h, GLAY_ROUND_ZERO, clamped), pb_inline,
        clamped);
  }
  *inline_bb = glay_unit_min_of(*inline_bb, inl);
  return GLAY_OK;
}

/* What a value needing the intrinsic sizes does when they were not given: tell the caller, which measures and asks again. */
static GLAY_Result report_needed(bool * needs, GLAY_Error * error) {
  if (!needs) {
    return fail(error, GLAY_ERR_INTERNAL, "An intrinsic size keyword was resolved without the box's intrinsic sizes", NULL);
  }
  *needs = true;
  return GLAY_OK;
}

/* CSS 2 §10.3.3 for one tentative content width (`width` NULL: auto). */
static void solve(GLAY_Unit cb, GLAY_Unit pb, const GLAY_Unit * width, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit * content,
    GLAY_Unit * used_ms, GLAY_Unit * used_me, bool * clamped) {
  if (!width) {
    /* "If 'width' is set to 'auto', any other 'auto' values become '0' and 'width' follows from the
       resulting equality." The content width is never negative; what the floor leaves over-constrains
       the equation, which the inline-end margin absorbs below. */
    GLAY_Unit w = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), pb, clamped);
    *content = glay_unit_max_of(w, glay_unit_zero());
    *used_ms = ms.value;
  }
  else {
    GLAY_Unit rest;
    *content = *width;
    /* "If 'width' is not 'auto' and 'border-left-width' + ... + 'margin-right' is larger than the width
       of the containing block, then any 'auto' values for 'margin-left' or 'margin-right' are, for the
       following rules, treated as zero." */
    rest = glay_unit_sub(glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), pb, clamped),
        *width, clamped);
    if (glay_unit_cmp(rest, glay_unit_zero()) < 0) {
      ms.is_auto = false;
      me.is_auto = false;
    }
    if (ms.is_auto && me.is_auto) {
      /* "If both 'margin-left' and 'margin-right' are 'auto', their used values are equal." The leftover
         is not negative here; an odd 1/64 goes to the end side (the start half is truncated). */
      *used_ms = glay_unit_mul_div(rest, 1, 2, GLAY_ROUND_ZERO, clamped);
    }
    else if (ms.is_auto) {
      *used_ms = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, me.value, clamped), pb, clamped), *width, clamped);
    }
    else {
      /* Only the end margin auto, or none: over-constrained, so the inline-end margin (of the containing
         block's direction) takes what is left (CSS Writing Modes 4, 7.1: the rules are in the containing
         block's writing mode). */
      *used_ms = ms.value;
    }
  }
  *used_me = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, *used_ms, clamped), pb, clamped), *content, clamped);
}

/* glay__block_inline_size(), and with `room` glay__beside_inline_size(). */
static GLAY_Result block_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb, const GLAY_Unit * room, const GLAY_Size * block_basis, const GLAY_Size * block_avail, uint8_t joined,
    bool fit_auto, const GLAY_Intrinsic * sizes, const GLAY_Size * through, GLAY_InlineUsed * out, bool * needs, bool * clamped,
    GLAY_Error * error) {
  GLAY_Edges padding, border;
  GLAY_Margin ms, me, bs, be;
  GLAY_SizeValue sv[3];
  Limit lim[3];
  GLAY_Size basis;
  GLAY_Unit content, used_ms, used_me, w, lo, hi;
  GLAY_Size block_room;
  const GLAY_Unit fill = room ? *room : cb;
  Transfer t;
  Axis x;
  GLAY_Result r;
  if (needs) {
    *needs = false;
  }
  /* The box's inline axis is its containing block's (an orthogonal one is glay__fit_inline_size()'s), so the
     containing block's flow names the box's own inline sides, in some order, and the sums are the same. */
  if ((r = glay__read_padding_border(props, style, cb_flow, cb, &padding, &border, clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, style, cb_flow, cb, &ms, &me, &bs, &be, clamped, error)) != GLAY_OK ||
      (r = read_axis_sizes(props, NULL, style, cb_flow, true, sv, error)) != GLAY_OK) {
    return r;
  }
  block_room = glay__stretch_room(block_avail, cb_flow, false, bs.value, be.value, joined, clamped);
  if (room) {
    memset(&ms, 0, sizeof ms);
    memset(&me, 0, sizeof me);
  }
  if (fit_auto && sv[0].kind == GLAY_SV_AUTO) {
    sv[0].kind = GLAY_SV_FIT_CONTENT;
  }
  basis.kind = GLAY_SIZE_DEFINITE;
  basis.value = cb;
  memset(&x, 0, sizeof x);
  x.basis = &basis;
  x.available.kind = GLAY_SIZE_DEFINITE;
  x.available.value = fill;
  x.pb = inline_pb(&padding, &border, clamped);
  x.margins = glay_unit_add(ms.value, me.value, clamped); /* an `auto` margin's value is 0 */
  x.border_box = glay__border_box(props, style);
  x.sizes = sizes;
  x.clamped = clamped;
  if (through) {
    memset(&t, 0, sizeof t);
    t.size.has = through->kind == GLAY_SIZE_DEFINITE;
    t.size.value = through->value;
  }
  else if ((r = ratio_transfer(props, NULL, style, cb_flow, block_basis, &block_room, glay_unit_add(bs.value, be.value, clamped), NULL,
                x.pb, block_pb(&padding, &border, clamped), &t, clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((r = ratio_axis(&x, sv, &t, lim, error)) != GLAY_OK) {
    return r;
  }
  if (ratio_held(&sv[0], &lim[0])) {
    if ((r = ratio_limits(&x, props, style, sv, &t, t.size.has, lim, error)) != GLAY_OK) {
      return r;
    }
  }
  if (x.needed) {
    return report_needed(needs, error);
  }
  if (lim[0].has && sv[0].kind == GLAY_SV_CONTAIN &&
      (r = contain_inline(props, NULL, style, cb_flow, block_basis, &block_room, glay_unit_add(bs.value, be.value, clamped), x.pb,
           block_pb(&padding, &border, clamped), &lim[0].value, clamped, error)) != GLAY_OK) {
    return r;
  }
  /* §10.3.3 with the preferred size as the tentative width (an intrinsic keyword, stretch and fit-content give one; an
     automatic one with a ratio and a definite block size, that through the ratio), or `auto`, which fills the containing
     block. */
  if (!lim[0].has && t.size.has) {
    if ((r = calc_auto(&x, &lim[0], t.size.value, &w, error)) != GLAY_OK) {
      return r;
    }
    w = glay_unit_sub(w, x.pb, clamped);
    solve(fill, x.pb, &w, ms, me, &content, &used_ms, &used_me, clamped);
  }
  else if (lim[0].has) {
    w = glay_unit_sub(lim[0].value, x.pb, clamped);
    solve(fill, x.pb, &w, ms, me, &content, &used_ms, &used_me, clamped);
  }
  else {
    solve(fill, x.pb, NULL, ms, me, &content, &used_ms, &used_me, clamped);
    if (lim[0].calc) {
      /* calc-size(auto, ...): the width `auto` gives, put through the calculation, is then the tentative width. */
      if ((r = calc_auto(&x, &lim[0], glay_unit_add(content, x.pb, clamped), &w, error)) != GLAY_OK) {
        return r;
      }
      w = glay_unit_sub(w, x.pb, clamped);
      solve(fill, x.pb, &w, ms, me, &content, &used_ms, &used_me, clamped);
    }
  }
  /* §10.4: "If the tentative used width is greater than 'max-width', the rules above are applied again,
     but this time using the computed value of 'max-width' as the computed value for 'width'. If the
     resulting width is smaller than 'min-width', the rules above are applied again, but this time using
     the value of 'min-width' as the computed value for 'width'." The limits are border boxes here, never below the
     padding and border, so their content boxes are never negative. */
  if (lim[2].has && glay_unit_cmp(content, (hi = glay_unit_sub(lim[2].value, x.pb, clamped))) > 0) {
    solve(fill, x.pb, &hi, ms, me, &content, &used_ms, &used_me, clamped);
  }
  lo = lim[1].has ? glay_unit_sub(lim[1].value, x.pb, clamped) : glay_unit_zero();
  if (glay_unit_cmp(content, lo) < 0) {
    solve(fill, x.pb, &lo, ms, me, &content, &used_ms, &used_me, clamped);
  }
  out->border_box = glay_unit_add(content, x.pb, clamped);
  out->margin_start = used_ms;
  out->margin_end = used_me;
  return GLAY_OK;
}

GLAY_Result glay__block_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb, const GLAY_Size * block_basis, const GLAY_Size * block_avail, uint8_t joined,
    bool fit_auto, const GLAY_Intrinsic * sizes, const GLAY_Size * through, GLAY_InlineUsed * out, bool * needs, bool * clamped,
    GLAY_Error * error) {
  return block_inline_size(props, style, cb_flow, cb, NULL, block_basis, block_avail, joined, fit_auto, sizes, through, out, needs, clamped,
      error);
}

GLAY_Result glay__beside_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb, GLAY_Unit room, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    uint8_t joined, bool fit_auto, const GLAY_Intrinsic * sizes, GLAY_Unit * border_box, bool * needs, bool * clamped,
    GLAY_Error * error) {
  GLAY_InlineUsed used;
  GLAY_Result r = block_inline_size(props, style, cb_flow, cb, &room, block_basis, block_avail, joined, fit_auto, sizes, NULL, &used,
      needs, clamped, error);
  if (r == GLAY_OK && !(needs && *needs)) {
    *border_box = used.border_box;
  }
  return r;
}

void glay__child_space(const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * cb_percent_block,
    const GLAY_Size * cb_available_block, GLAY_Unit border_box_inline, const GLAY_Environment * environment,
    const GLAY_Scrollport * scrollport, GLAY_ConstraintSpace * out) {
  glay_space_init(out);
  if (scrollport) {
    out->scrollport = *scrollport;
  }
  out->flow = *flow;
  out->available_inline.kind = GLAY_SIZE_DEFINITE;
  out->available_inline.value = cb_inline;
  out->percent_inline = out->available_inline;
  out->available_block = *cb_available_block;
  out->percent_block = *cb_percent_block;
  out->fixed_inline.kind = GLAY_SIZE_DEFINITE;
  out->fixed_inline.value = border_box_inline;
  out->environment = environment;
}

void glay__solve_inline_margins(GLAY_Unit cb_inline, GLAY_Unit extent, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit * used_ms,
    GLAY_Unit * used_me, bool * clamped) {
  GLAY_Unit content;
  solve(cb_inline, glay_unit_zero(), &extent, ms, me, &content, used_ms, used_me, clamped);
}

void glay__take_cell_borders(const GLAY_CellBorders * borders, const GMARK_CSS_Flow * flow, GLAY_Edges * border) {
  if (borders && borders->collapsed) {
    border->inline_start = borders->width[gmark_css_flow_inline_side(flow, false)];
    border->inline_end = borders->width[gmark_css_flow_inline_side(flow, true)];
    border->block_start = borders->width[gmark_css_flow_block_side(flow, false)];
    border->block_end = borders->width[gmark_css_flow_block_side(flow, true)];
  }
}

static GLAY_Result fit_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_CellBorders * borders,
    const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, const GLAY_Size * cb_inline, const GLAY_Size * basis, const GLAY_Size * block_basis,
    const GLAY_Size * block_avail, uint8_t joined, const GLAY_Size * letter_block, const GLAY_Size * letter_inline, GLAY_Unit available,
    const GLAY_Intrinsic * sizes, bool stretch_auto, bool within, GLAY_Unit * border_box, bool * needs, bool * clamped,
    GLAY_Error * error) {
  GLAY_Edges padding, border;
  GLAY_Margin ms, me, bs, be;
  GLAY_SizeValue sv[3];
  Limit lim[3];
  GLAY_Unit zero = glay_unit_zero(), used;
  GLAY_Size block_room;
  const GLAY_Unit * pbasis = basis_of(cb_inline);
  bool held;
  Transfer t;
  Axis x;
  GLAY_Result r;
  if (needs) {
    *needs = false;
  }
  /* Padding and margin percentages are of the containing block's inline size; where that is being found (a measure of
     the containing block), they are cyclic and resolve against zero (CSS Sizing 3, 5.2.1). */
  if (!pbasis) {
    pbasis = &zero;
  }
  if ((r = glay__read_padding_border(props, style, flow, *pbasis, &padding, &border, clamped, error)) != GLAY_OK ||
      (r = glay__box_read_margins(props, box, style, flow, *pbasis, &ms, &me, &bs, &be, clamped, error)) != GLAY_OK ||
      (r = read_axis_sizes(props, box, style, flow, true, sv, error)) != GLAY_OK) {
    return r;
  }
  glay__take_cell_borders(borders, flow, &border);
  held = stretch_auto && sv[0].kind == GLAY_SV_AUTO;
  if (held) {
    sv[0].kind = GLAY_SV_STRETCH;
  }
  memset(&x, 0, sizeof x);
  x.basis = basis;
  x.available.kind = GLAY_SIZE_DEFINITE;
  x.available.value = available;
  x.pb = inline_pb(&padding, &border, clamped);
  x.margins = glay_unit_add(ms.value, me.value, clamped);
  x.joined = joined_inline(flow, ms.value, me.value, joined, clamped);
  block_room = glay__stretch_room(block_avail, flow, false, bs.value, be.value, joined, clamped);
  x.border_box = within || glay__border_box(props, style);
  x.sizes = sizes;
  x.clamped = clamped;
  if ((r = ratio_transfer(props, box, style, flow, block_basis, &block_room, glay_unit_add(bs.value, be.value, clamped), letter_block,
           x.pb, block_pb(&padding, &border, clamped), &t, clamped, error)) != GLAY_OK ||
      (r = ratio_axis(&x, sv, &t, lim, error)) != GLAY_OK) {
    return r;
  }
  if ((held || ratio_held(&sv[0], &lim[0])) && !(letter_inline && letter_inline->kind == GLAY_SIZE_DEFINITE)) {
    /* An automatic size that stretches is held by the transferred limits too; it did not come through the ratio. */
    if ((r = ratio_limits(&x, props, style, sv, &t, t.size.has && !held, lim, error)) != GLAY_OK) {
      return r;
    }
  }
  if (lim[0].has && sv[0].kind == GLAY_SV_CONTAIN &&
      (r = contain_inline(props, box, style, flow, block_basis, &block_room, glay_unit_add(bs.value, be.value, clamped), x.pb,
           block_pb(&padding, &border, clamped), &lim[0].value, clamped, error)) != GLAY_OK) {
    return r;
  }
  used = lim[0].value;
  if (!lim[0].has && letter_inline && letter_inline->kind == GLAY_SIZE_DEFINITE) {
    /* An atomic initial letter orthogonal to its block container: "if the box has an automatic block size (height:
       auto), then its block size is determined as for an inline initial letter with border-box alignment, and is
       definite" (CSS Inline 3, Sizing the Initial Letter Box). That size spans the lines, in the block container's block
       axis, which is this box's inline axis: its border box there, no smaller than its padding and border. */
    if (x.needed) {
      return report_needed(needs, error);
    }
    *border_box = clamp_size(glay_unit_max_of(letter_inline->value, x.pb), lim);
    return GLAY_OK;
  }
  if (!lim[0].has) {
    if (t.size.has) {
      if ((r = calc_auto(&x, &lim[0], t.size.value, &used, error)) != GLAY_OK) {
        return r;
      }
      *border_box = clamp_size(used, lim);
      if (x.needed) {
        return report_needed(needs, error);
      }
      return GLAY_OK;
    }
    /* An automatic inline size (or a percentage of an indefinite basis, which is one): CSS 2 §10.3.9's shrink-to-fit
       width, min(max(preferred minimum width, available width), preferred width), which is CSS Writing Modes 4, 7.3.2's
       min(max-content, max(min-content, constraint)), the constraint stretch-fitting the available space. */
    if (fit(&x, x.available, &used) && (r = calc_auto(&x, &lim[0], used, &used, error)) != GLAY_OK) {
      return r;
    }
  }
  if (x.needed) {
    return report_needed(needs, error);
  }
  *border_box = clamp_size(used, lim);
  return GLAY_OK;
}

GLAY_Result glay__fit_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, const GLAY_Size * cb_inline, const GLAY_Size * basis, const GLAY_Size * block_basis,
    const GLAY_Size * block_avail, uint8_t joined, const GLAY_Size * letter_block, const GLAY_Size * letter_inline, GLAY_Unit available,
    const GLAY_Intrinsic * sizes, bool stretch_auto, GLAY_Unit * border_box, bool * needs, bool * clamped,
    GLAY_Error * error) {
  return fit_inline_size(props, box, NULL, style, flow, cb_inline, basis, block_basis, block_avail, joined, letter_block,
      letter_inline, available, sizes, stretch_auto, false, border_box, needs, clamped, error);
}

GLAY_Result glay__fit_cell_inline_size(const GLAY_FlowProps * props, const GLAY_CellBorders * borders,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, const GLAY_Size * cb_inline, const GLAY_Size * basis,
    const GLAY_Size * block_basis, const GLAY_Size * block_avail, GLAY_Unit available, const GLAY_Intrinsic * sizes,
    bool within, GLAY_Unit * border_box, bool * needs, bool * clamped, GLAY_Error * error) {
  return fit_inline_size(props, NULL, borders, style, flow, cb_inline, basis, block_basis, block_avail, 0, NULL, NULL, available,
      sizes, false, within, border_box, needs, clamped, error);
}

GLAY_Result glay__letter_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool inline_axis, const GLAY_Size * basis, GLAY_Unit margins, GLAY_Unit pb, GLAY_Unit automatic, GLAY_Unit * border_box,
    bool * is_auto, bool * clamped, GLAY_Error * error) {
  GLAY_SizeValue sv[3];
  Limit lim[3];
  GLAY_Intrinsic own;
  Axis x;
  GLAY_Result r;
  if ((r = read_axis_sizes(props, NULL, style, flow, inline_axis, sv, error)) != GLAY_OK) {
    return r;
  }
  /* Its content is one line laid out as wide as it is: its min-content and max-content sizes are both the automatic one. */
  own.min_content = own.max_content = glay_unit_max_of(automatic, pb);
  memset(&x, 0, sizeof x);
  x.basis = basis;
  if (basis && basis->kind == GLAY_SIZE_DEFINITE) {
    x.available = *basis;
  }
  else {
    x.available.kind = GLAY_SIZE_INDEFINITE;
  }
  x.pb = pb;
  x.margins = margins;
  x.border_box = glay__border_box(props, style);
  x.sizes = &own;
  x.clamped = clamped;
  if ((r = limits(&x, sv, lim, error)) != GLAY_OK) {
    return r;
  }
  if (is_auto) {
    *is_auto = !lim[0].has;
  }
  if (!lim[0].has && (r = calc_auto(&x, &lim[0], own.max_content, &lim[0].value, error)) != GLAY_OK) {
    return r;
  }
  *border_box = clamp_size(lim[0].value, lim);
  return GLAY_OK;
}

GLAY_Result glay__inline_contribution(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, const GLAY_Size * basis, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    uint8_t joined, const GLAY_Size * letter_block, const GLAY_Intrinsic * sizes, GLAY_Intrinsic * out, bool * needs, bool * clamped,
    bool compressible, GLAY_Error * error) {
  return glay__edged_contribution(props, style, cb_flow, basis, basis, block_basis, block_avail, joined, letter_block, sizes, out,
      needs, clamped, compressible, error);
}

GLAY_Result glay__edged_contribution(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, const GLAY_Size * edge_basis, const GLAY_Size * basis, const GLAY_Size * block_basis,
    const GLAY_Size * block_avail, uint8_t joined, const GLAY_Size * letter_block, const GLAY_Intrinsic * sizes, GLAY_Intrinsic * out, bool * needs, bool * clamped,
    bool compressible, GLAY_Error * error) {
  GLAY_Edges padding, border;
  GLAY_Margin ms, me, bs, be;
  GLAY_SizeValue sv[3];
  GLAY_Unit zero = glay_unit_zero(), v[2];
  const GLAY_Unit * pbasis = basis_of(edge_basis);
  GLAY_Size block_room;
  bool compress;
  Transfer t;
  Axis x;
  GLAY_Result r;
  if (needs) {
    *needs = false;
  }
  /* CSS Sizing 3, 5.2.1: a cyclic percentage in a margin or padding resolves against zero. */
  if (!pbasis) {
    pbasis = &zero;
  }
  if ((r = glay__read_padding_border(props, style, cb_flow, *pbasis, &padding, &border, clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, style, cb_flow, *pbasis, &ms, &me, &bs, &be, clamped, error)) != GLAY_OK ||
      (r = read_axis_sizes(props, NULL, style, cb_flow, true, sv, error)) != GLAY_OK) {
    return r;
  }
  memset(&x, 0, sizeof x);
  x.basis = basis;
  x.pb = inline_pb(&padding, &border, clamped);
  x.margins = glay_unit_add(ms.value, me.value, clamped); /* an `auto` margin contributes nothing */
  x.border_box = glay__border_box(props, style);
  x.sizes = sizes;
  x.clamped = clamped;
  compress = compressed(props, style, sv);
  block_room = glay__stretch_room(block_avail, cb_flow, false, bs.value, be.value, joined, clamped);
  if ((r = ratio_transfer(props, NULL, style, cb_flow, block_basis, &block_room, glay_unit_add(bs.value, be.value, clamped), letter_block, x.pb,
           block_pb(&padding, &border, clamped), &t, clamped, error)) != GLAY_OK) {
    return r;
  }
  for (int c = 0; c < 2; c++) {
    /* The min-content contribution is the box's outer size under a min-content constraint, the max-content one under a
       max-content constraint: `fit-content` gives the box's min-content and max-content sizes, `stretch` its initial
       value. */
    Limit lim[3];
    x.available.kind = c == 0 ? GLAY_SIZE_MIN_CONTENT : GLAY_SIZE_MAX_CONTENT;
    x.available.value = glay_unit_zero();
    /* CSS Sizing 3, 5.2.2: a compressible control's cyclic percentage is zero for its min-content contribution. Only its preferred size's:
       both pinned browsers leave such a percentage of its max size `none`. */
    x.compressed_percent = c == 0 && compressible;
    if ((r = ratio_axis(&x, sv, &t, lim, error)) != GLAY_OK) {
      return r;
    }
    if (ratio_held(&sv[0], &lim[0])) {
      if ((r = ratio_limits(&x, props, style, sv, &t, t.size.has, lim, error)) != GLAY_OK) {
        return r;
      }
    }
    v[c] = lim[0].value;
    if (!lim[0].has && t.size.has) {
      /* An automatic size with a ratio and a definite block size contributes that through the ratio (CSS Sizing 4,
         5.1). */
      v[c] = t.size.value;
    }
    else if (!lim[0].has && c == 0 && compress) {
      /* CSS Sizing 4: a compressed min-content contribution "is calculated by pretending the box were empty, except
         when factoring in sizing constraints imposed by explicit min-content, max-content, and fit-content values of
         the sizing properties": an automatic size is an empty content box's, the padding and border; those values, and
         the min and max, still apply. */
      v[c] = x.pb;
    }
    else if (!lim[0].has) {
      /* An automatic size contributes the box's own min-content or max-content size. */
      const GLAY_Intrinsic * s = sizes_of(&x);
      v[c] = s ? (c == 0 ? s->min_content : s->max_content) : glay_unit_zero();
    }
    /* calc-size(auto, ...): the automatic contribution, put through the calculation. */
    if (!lim[0].has && (r = calc_auto(&x, &lim[0], v[c], &v[c], error)) != GLAY_OK) {
      return r;
    }
    v[c] = glay_unit_add(clamp_size(v[c], lim), x.margins, clamped);
  }
  if (x.needed) {
    return report_needed(needs, error);
  }
  out->min_content = v[0];
  out->max_content = v[1];
  return GLAY_OK;
}

/* ---- tables ---- */

bool glay__table_wrapper(const GLAY_Box * box) {
  return glay__box_table(box)->part == GLAY_TABLE_BOX_WRAPPER;
}

GLAY_Result glay__table_margins(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit basis,
    GLAY_Margin * is, GLAY_Margin * ie, GLAY_Margin * bs, GLAY_Margin * be, bool * clamped, GLAY_Error * error) {
  if (glay_box_anonymous(box)) {
    memset(is, 0, sizeof *is);
    *ie = *bs = *be = *is;
    return GLAY_OK;
  }
  return glay__box_read_margins(props, box, (const GMARK_CSS_Computed_Style *)glay_box_style(box), flow, basis, is, ie, bs, be,
      clamped, error);
}

/* What the functions below read of a table: its sizing properties and the axis they are resolved in, whose intrinsic sizes
   are the table's. Percentages of its padding and margins are of `cb_inline`, 0 where that is being found. */
typedef struct TableAxis {
  const GMARK_CSS_Computed_Style * style; /* NULL: anonymous */
  GLAY_SizeValue sv[3];
  GLAY_Unit pb_block, block_margins;
  GLAY_Size block_room; /* what a stretch-fit block size fits the block margins into */
  Axis x;
} TableAxis;

static GLAY_Result table_axis(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * cb_inline, const GLAY_Size * basis, const GLAY_Size * block_avail, const GLAY_TableIntrinsic * table, uint8_t joined,
    TableAxis * t, bool * clamped, GLAY_Error * error) {
  GLAY_Edges padding, border;
  GLAY_Margin is, ie, bs, be;
  const GLAY_Unit * pbasis = basis_of(cb_inline);
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  memset(t, 0, sizeof *t);
  t->x.basis = basis;
  t->x.sizes = &table->sizes;
  t->x.clamped = clamped;
  t->sv[0].kind = t->sv[1].kind = GLAY_SV_AUTO;
  t->sv[2].kind = GLAY_SV_NONE;
  if (glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  t->style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  if (!pbasis) {
    pbasis = &zero;
  }
  if ((r = glay__read_padding_border(props, t->style, flow, *pbasis, &padding, &border, clamped, error)) != GLAY_OK ||
      (r = glay__table_margins(props, box, flow, *pbasis, &is, &ie, &bs, &be, clamped, error)) != GLAY_OK ||
      (r = read_axis_sizes(props, box, t->style, flow, true, t->sv, error)) != GLAY_OK) {
    return r;
  }
  t->x.pb = table->edges.collapsed ? table->edges.inline_edges : inline_pb(&padding, &border, clamped);
  t->x.margins = glay_unit_add(is.value, ie.value, clamped);
  t->x.joined = joined_inline(flow, is.value, ie.value, joined, clamped);
  t->x.border_box = glay__border_box(props, t->style);
  t->pb_block = table->edges.collapsed ? table->edges.block_edges : block_pb(&padding, &border, clamped);
  t->block_margins = glay_unit_add(bs.value, be.value, clamped);
  t->block_room = glay__stretch_room(block_avail, flow, false, bs.value, be.value, joined, clamped);
  return GLAY_OK;
}

/* The used size in the space `t->x.available`. The keywords read the table's own max-content size; its automatic size
   counts the percentages of its columns, except as a contribution (`automatic` false; table_width.h, glay__table_sum()). */
static GLAY_Result table_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * block_basis, const GLAY_TableIntrinsic * table, bool automatic, TableAxis * t, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  Limit lim[3];
  Transfer through;
  GLAY_Unit used;
  GLAY_Result r;
  memset(&through, 0, sizeof through);
  if ((t->style && (r = ratio_transfer(props, box, t->style, flow, block_basis, &t->block_room, t->block_margins, NULL, t->x.pb,
                        t->pb_block, &through, clamped, error)) != GLAY_OK) ||
      (r = ratio_axis(&t->x, t->sv, &through, lim, error)) != GLAY_OK) {
    return r;
  }
  if (t->style && ratio_held(&t->sv[0], &lim[0])) {
    /* (that it is as wide as its columns at the least is seen to below) */
    if ((r = ratio_limits(&t->x, props, t->style, t->sv, &through, false, lim, error)) != GLAY_OK) {
      return r;
    }
  }
  if (lim[0].has && t->sv[0].kind == GLAY_SV_CONTAIN && t->x.available.kind == GLAY_SIZE_DEFINITE &&
      (r = contain_inline(props, box, t->style, flow, block_basis, &t->block_room, t->block_margins, t->x.pb, t->pb_block,
           &lim[0].value, clamped, error)) != GLAY_OK) {
    return r;
  }
  used = lim[0].value;
  if (!lim[0].has) {
    used = through.size.value;
    if (!through.size.has) {
      const GLAY_Intrinsic own = {table->sizes.min_content, automatic ? table->automatic : table->sizes.max_content};
      t->x.sizes = &own;
      (void)fit(&t->x, t->x.available, &used);
      t->x.sizes = &table->sizes;
    }
    if ((r = calc_auto(&t->x, &lim[0], used, &used, error)) != GLAY_OK) {
      return r;
    }
  }
  *out = glay_unit_max_of(clamp_size(used, lim), table->sizes.min_content);
  return GLAY_OK;
}

GLAY_Result glay__table_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * cb_inline, const GLAY_Size * basis, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    uint8_t joined, GLAY_Unit available, GLAY_Unit fitted, bool stretch, const GLAY_TableIntrinsic * table, GLAY_Unit * border_box,
    bool * clamped, GLAY_Error * error) {
  TableAxis t;
  GLAY_Result r = table_axis(props, box, flow, cb_inline, basis, block_avail, table, joined, &t, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (stretch && t.sv[0].kind == GLAY_SV_AUTO) {
    t.sv[0].kind = GLAY_SV_STRETCH;
  }
  t.x.available.kind = GLAY_SIZE_DEFINITE;
  t.x.available.value = available;
  t.x.fitted.kind = GLAY_SIZE_DEFINITE;
  t.x.fitted.value = fitted;
  return table_size(props, box, flow, block_basis, table, true, &t, border_box, clamped, error);
}

GLAY_Result glay__table_contribution(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * basis, const GLAY_Size * block_basis, const GLAY_Size * block_avail, uint8_t joined,
    const GLAY_TableIntrinsic * table, GLAY_Intrinsic * out, bool * clamped, GLAY_Error * error) {
  TableAxis t;
  GLAY_Unit v[2];
  GLAY_Result r = table_axis(props, box, flow, basis, basis, block_avail, table, joined, &t, clamped, error);
  for (int c = 0; r == GLAY_OK && c < 2; c++) {
    t.x.available.kind = c == 0 ? GLAY_SIZE_MIN_CONTENT : GLAY_SIZE_MAX_CONTENT;
    r = table_size(props, box, flow, block_basis, table, false, &t, &v[c], clamped, error);
  }
  if (r == GLAY_OK) {
    out->min_content = glay_unit_add(v[0], t.x.margins, clamped);
    out->max_content = glay_unit_add(v[1], t.x.margins, clamped);
  }
  return r;
}

bool glay__inline_padding_needs_basis(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow) {
  GMARK_CSS_Side side[4];
  logical_sides(flow, side);
  for (size_t i = 0; i < 2; i++) {
    const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, props->padding[side[i]]));
    GLAY_Unit out;
    GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
    bool clamped = false;
    if (v && glay_length_resolve(v, NULL, glay__used_zoom(style), &out, &kind, &clamped, NULL) == GLAY_OK &&
        kind == GLAY_LENGTH_NEEDS_BASIS) {
      return true;
    }
  }
  return false;
}

bool glay__inline_size_needs_basis(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow) {
  GLAY_SizeValue sv[3];
  GLAY_Unit out;
  GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
  bool clamped = false;
  return read_axis_sizes(props, NULL, style, flow, true, sv, NULL) == GLAY_OK && sv[0].kind == GLAY_SV_LENGTH &&
         glay_length_resolve(sv[0].value, NULL, sv[0].zoom, &out, &kind, &clamped, NULL) == GLAY_OK && kind == GLAY_LENGTH_NEEDS_BASIS;
}

void glay__measure_space(const GMARK_CSS_Flow * flow, const GLAY_Size * cb_inline, const GLAY_Size * cb_percent_block,
    const GLAY_Size * cb_available_block, const GLAY_Environment * environment, const GLAY_Scrollport * scrollport,
    GLAY_ConstraintSpace * out) {
  glay_space_init(out);
  if (scrollport) {
    out->scrollport = *scrollport;
  }
  out->flow = *flow;
  out->available_inline = *cb_inline;
  out->percent_inline = *cb_inline;
  out->available_block = *cb_available_block;
  out->percent_block = *cb_percent_block;
  out->environment = environment;
}
