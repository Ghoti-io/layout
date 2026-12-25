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
 * The styled tree's table checks and the change contract (styled.h).
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/styled.h>

#include <math.h>
#include <stddef.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static const char * const callback_names[GLAY_STYLED_CB_COUNT] = {
    "root", "parent", "first_child", "next_sibling", "kind", "style", "text", "replaced", "html_name", "counter_style", "lang",
    "image", "html_rendering", "style_with_parents", "containers", "container_reads", "container_style",
    "feature_values", "media_assumed", "url_shape", "element_name", "top_layer",
    "implicit_anchor", "tree_scope_parent", "position_option_style", "position_option", "highlight_style",
    "anonymous_style", "cell_spans", "image_alpha", "page_style", "page_descriptor", "link_target",
    "math_attribute", "math_length", "viewport", "fragment_style", "style_in_fragments", "fragments_alike",
    "scroll_target", "scroll_states", "state_style",
};

// The end of each callback's field: a table whose size reaches it has the field.
static size_t callback_end(GLAY_StyledCallback callback) {
  switch (callback) {
  case GLAY_STYLED_CB_ROOT: return offsetof(GLAY_StyledTree, root) + sizeof(((GLAY_StyledTree *)0)->root);
  case GLAY_STYLED_CB_PARENT: return offsetof(GLAY_StyledTree, parent) + sizeof(((GLAY_StyledTree *)0)->parent);
  case GLAY_STYLED_CB_FIRST_CHILD: return offsetof(GLAY_StyledTree, first_child) + sizeof(((GLAY_StyledTree *)0)->first_child);
  case GLAY_STYLED_CB_NEXT_SIBLING: return offsetof(GLAY_StyledTree, next_sibling) + sizeof(((GLAY_StyledTree *)0)->next_sibling);
  case GLAY_STYLED_CB_KIND: return offsetof(GLAY_StyledTree, kind) + sizeof(((GLAY_StyledTree *)0)->kind);
  case GLAY_STYLED_CB_STYLE: return offsetof(GLAY_StyledTree, style) + sizeof(((GLAY_StyledTree *)0)->style);
  case GLAY_STYLED_CB_TEXT: return offsetof(GLAY_StyledTree, text) + sizeof(((GLAY_StyledTree *)0)->text);
  case GLAY_STYLED_CB_REPLACED: return offsetof(GLAY_StyledTree, replaced) + sizeof(((GLAY_StyledTree *)0)->replaced);
  case GLAY_STYLED_CB_HTML_NAME: return offsetof(GLAY_StyledTree, html_name) + sizeof(((GLAY_StyledTree *)0)->html_name);
  case GLAY_STYLED_CB_COUNTER_STYLE: return offsetof(GLAY_StyledTree, counter_style) + sizeof(((GLAY_StyledTree *)0)->counter_style);
  case GLAY_STYLED_CB_LANG: return offsetof(GLAY_StyledTree, lang) + sizeof(((GLAY_StyledTree *)0)->lang);
  case GLAY_STYLED_CB_IMAGE: return offsetof(GLAY_StyledTree, image) + sizeof(((GLAY_StyledTree *)0)->image);
  case GLAY_STYLED_CB_HTML_RENDERING:
    return offsetof(GLAY_StyledTree, html_rendering) + sizeof(((GLAY_StyledTree *)0)->html_rendering);
  case GLAY_STYLED_CB_STYLE_WITH_PARENTS:
    return offsetof(GLAY_StyledTree, style_with_parents) + sizeof(((GLAY_StyledTree *)0)->style_with_parents);
  case GLAY_STYLED_CB_CONTAINERS: return offsetof(GLAY_StyledTree, containers) + sizeof(((GLAY_StyledTree *)0)->containers);
  case GLAY_STYLED_CB_CONTAINER_READS:
    return offsetof(GLAY_StyledTree, container_reads) + sizeof(((GLAY_StyledTree *)0)->container_reads);
  case GLAY_STYLED_CB_CONTAINER_STYLE:
    return offsetof(GLAY_StyledTree, container_style) + sizeof(((GLAY_StyledTree *)0)->container_style);
  case GLAY_STYLED_CB_FEATURE_VALUES:
    return offsetof(GLAY_StyledTree, feature_values) + sizeof(((GLAY_StyledTree *)0)->feature_values);
  case GLAY_STYLED_CB_MEDIA_ASSUMED:
    return offsetof(GLAY_StyledTree, media_assumed) + sizeof(((GLAY_StyledTree *)0)->media_assumed);
  case GLAY_STYLED_CB_URL_SHAPE: return offsetof(GLAY_StyledTree, url_shape) + sizeof(((GLAY_StyledTree *)0)->url_shape);
  case GLAY_STYLED_CB_ELEMENT_NAME:
    return offsetof(GLAY_StyledTree, element_name) + sizeof(((GLAY_StyledTree *)0)->element_name);
  case GLAY_STYLED_CB_TOP_LAYER: return offsetof(GLAY_StyledTree, top_layer) + sizeof(((GLAY_StyledTree *)0)->top_layer);
  case GLAY_STYLED_CB_IMPLICIT_ANCHOR:
    return offsetof(GLAY_StyledTree, implicit_anchor) + sizeof(((GLAY_StyledTree *)0)->implicit_anchor);
  case GLAY_STYLED_CB_TREE_SCOPE_PARENT:
    return offsetof(GLAY_StyledTree, tree_scope_parent) + sizeof(((GLAY_StyledTree *)0)->tree_scope_parent);
  case GLAY_STYLED_CB_POSITION_OPTION_STYLE:
    return offsetof(GLAY_StyledTree, position_option_style) + sizeof(((GLAY_StyledTree *)0)->position_option_style);
  case GLAY_STYLED_CB_POSITION_OPTION:
    return offsetof(GLAY_StyledTree, position_option) + sizeof(((GLAY_StyledTree *)0)->position_option);
  case GLAY_STYLED_CB_HIGHLIGHT_STYLE:
    return offsetof(GLAY_StyledTree, highlight_style) + sizeof(((GLAY_StyledTree *)0)->highlight_style);
  case GLAY_STYLED_CB_ANONYMOUS_STYLE:
    return offsetof(GLAY_StyledTree, anonymous_style) + sizeof(((GLAY_StyledTree *)0)->anonymous_style);
  case GLAY_STYLED_CB_CELL_SPANS: return offsetof(GLAY_StyledTree, cell_spans) + sizeof(((GLAY_StyledTree *)0)->cell_spans);
  case GLAY_STYLED_CB_IMAGE_ALPHA: return offsetof(GLAY_StyledTree, image_alpha) + sizeof(((GLAY_StyledTree *)0)->image_alpha);
  case GLAY_STYLED_CB_PAGE_STYLE: return offsetof(GLAY_StyledTree, page_style) + sizeof(((GLAY_StyledTree *)0)->page_style);
  case GLAY_STYLED_CB_PAGE_DESCRIPTOR: return offsetof(GLAY_StyledTree, page_descriptor) + sizeof(((GLAY_StyledTree *)0)->page_descriptor);
  case GLAY_STYLED_CB_LINK_TARGET: return offsetof(GLAY_StyledTree, link_target) + sizeof(((GLAY_StyledTree *)0)->link_target);
  case GLAY_STYLED_CB_MATH_ATTRIBUTE: return offsetof(GLAY_StyledTree, math_attribute) + sizeof(((GLAY_StyledTree *)0)->math_attribute);
  case GLAY_STYLED_CB_MATH_LENGTH: return offsetof(GLAY_StyledTree, math_length) + sizeof(((GLAY_StyledTree *)0)->math_length);
  case GLAY_STYLED_CB_VIEWPORT: return offsetof(GLAY_StyledTree, viewport) + sizeof(((GLAY_StyledTree *)0)->viewport);
  case GLAY_STYLED_CB_FRAGMENT_STYLE: return offsetof(GLAY_StyledTree, fragment_style) + sizeof(((GLAY_StyledTree *)0)->fragment_style);
  case GLAY_STYLED_CB_STYLE_IN_FRAGMENTS: return offsetof(GLAY_StyledTree, style_in_fragments) + sizeof(((GLAY_StyledTree *)0)->style_in_fragments);
  case GLAY_STYLED_CB_FRAGMENTS_ALIKE: return offsetof(GLAY_StyledTree, fragments_alike) + sizeof(((GLAY_StyledTree *)0)->fragments_alike);
  case GLAY_STYLED_CB_SCROLL_TARGET: return offsetof(GLAY_StyledTree, scroll_target) + sizeof(((GLAY_StyledTree *)0)->scroll_target);
  case GLAY_STYLED_CB_SCROLL_STATES: return offsetof(GLAY_StyledTree, scroll_states) + sizeof(((GLAY_StyledTree *)0)->scroll_states);
  case GLAY_STYLED_CB_STATE_STYLE: return offsetof(GLAY_StyledTree, state_style) + sizeof(((GLAY_StyledTree *)0)->state_style);
  case GLAY_STYLED_CB_COUNT: break;
  }
  return 0;
}

static bool callback_present(const GLAY_StyledTree * tree, GLAY_StyledCallback callback) {
  switch (callback) {
  case GLAY_STYLED_CB_ROOT: return tree->root != NULL;
  case GLAY_STYLED_CB_PARENT: return tree->parent != NULL;
  case GLAY_STYLED_CB_FIRST_CHILD: return tree->first_child != NULL;
  case GLAY_STYLED_CB_NEXT_SIBLING: return tree->next_sibling != NULL;
  case GLAY_STYLED_CB_KIND: return tree->kind != NULL;
  case GLAY_STYLED_CB_STYLE: return tree->style != NULL;
  case GLAY_STYLED_CB_TEXT: return tree->text != NULL;
  case GLAY_STYLED_CB_REPLACED: return tree->replaced != NULL;
  case GLAY_STYLED_CB_HTML_NAME: return tree->html_name != NULL;
  case GLAY_STYLED_CB_COUNTER_STYLE: return tree->counter_style != NULL;
  case GLAY_STYLED_CB_LANG: return tree->lang != NULL;
  case GLAY_STYLED_CB_IMAGE: return tree->image != NULL;
  case GLAY_STYLED_CB_HTML_RENDERING: return tree->html_rendering != NULL;
  case GLAY_STYLED_CB_STYLE_WITH_PARENTS: return tree->style_with_parents != NULL;
  case GLAY_STYLED_CB_CONTAINERS: return tree->containers != NULL;
  case GLAY_STYLED_CB_CONTAINER_READS: return tree->container_reads != NULL;
  case GLAY_STYLED_CB_CONTAINER_STYLE: return tree->container_style != NULL;
  case GLAY_STYLED_CB_FEATURE_VALUES: return tree->feature_values != NULL;
  case GLAY_STYLED_CB_MEDIA_ASSUMED: return tree->media_assumed != NULL;
  case GLAY_STYLED_CB_URL_SHAPE: return tree->url_shape != NULL;
  case GLAY_STYLED_CB_ELEMENT_NAME: return tree->element_name != NULL;
  case GLAY_STYLED_CB_TOP_LAYER: return tree->top_layer != NULL;
  case GLAY_STYLED_CB_IMPLICIT_ANCHOR: return tree->implicit_anchor != NULL;
  case GLAY_STYLED_CB_TREE_SCOPE_PARENT: return tree->tree_scope_parent != NULL;
  case GLAY_STYLED_CB_POSITION_OPTION_STYLE: return tree->position_option_style != NULL;
  case GLAY_STYLED_CB_POSITION_OPTION: return tree->position_option != NULL;
  case GLAY_STYLED_CB_HIGHLIGHT_STYLE: return tree->highlight_style != NULL;
  case GLAY_STYLED_CB_ANONYMOUS_STYLE: return tree->anonymous_style != NULL;
  case GLAY_STYLED_CB_CELL_SPANS: return tree->cell_spans != NULL;
  case GLAY_STYLED_CB_IMAGE_ALPHA: return tree->image_alpha != NULL;
  case GLAY_STYLED_CB_PAGE_STYLE: return tree->page_style != NULL;
  case GLAY_STYLED_CB_PAGE_DESCRIPTOR: return tree->page_descriptor != NULL;
  case GLAY_STYLED_CB_LINK_TARGET: return tree->link_target != NULL;
  case GLAY_STYLED_CB_MATH_ATTRIBUTE: return tree->math_attribute != NULL;
  case GLAY_STYLED_CB_MATH_LENGTH: return tree->math_length != NULL;
  case GLAY_STYLED_CB_VIEWPORT: return tree->viewport != NULL;
  case GLAY_STYLED_CB_FRAGMENT_STYLE: return tree->fragment_style != NULL;
  case GLAY_STYLED_CB_STYLE_IN_FRAGMENTS: return tree->style_in_fragments != NULL;
  case GLAY_STYLED_CB_FRAGMENTS_ALIKE: return tree->fragments_alike != NULL;
  case GLAY_STYLED_CB_SCROLL_TARGET: return tree->scroll_target != NULL;
  case GLAY_STYLED_CB_SCROLL_STATES: return tree->scroll_states != NULL;
  case GLAY_STYLED_CB_STATE_STYLE: return tree->state_style != NULL;
  case GLAY_STYLED_CB_COUNT: break;
  }
  return false;
}

const char * glay_styled_callback_name(GLAY_StyledCallback callback) {
  if ((int)callback < 0 || (int)callback >= (int)GLAY_STYLED_CB_COUNT) {
    return "unknown";
  }
  return callback_names[callback];
}

bool glay_styled_tree_has(const GLAY_StyledTree * tree, GLAY_StyledCallback callback) {
  if (!tree || (int)callback < 0 || (int)callback >= (int)GLAY_STYLED_CB_COUNT) {
    return false;
  }
  // A field beyond the caller's size is not read: the caller's struct may end before it.
  if (tree->size < callback_end(callback)) {
    return false;
  }
  return callback_present(tree, callback);
}

GLAY_Result glay_styled_tree_check(const GLAY_StyledTree * tree, GLAY_Error * error) {
  if (!tree) {
    return fail(error, GLAY_ERR_INVALID, "No styled tree was given", NULL);
  }
  if (tree->size < offsetof(GLAY_StyledTree, user) + sizeof tree->user) {
    return fail(error, GLAY_ERR_INVALID, "The styled tree's size does not reach its user pointer", "size");
  }
  for (int i = 0; i < (int)GLAY_STYLED_CB_COUNT; ++i) {
    GLAY_StyledCallback cb = (GLAY_StyledCallback)i;
    if (cb == GLAY_STYLED_CB_REPLACED || cb == GLAY_STYLED_CB_HTML_NAME || cb == GLAY_STYLED_CB_COUNTER_STYLE ||
        cb == GLAY_STYLED_CB_LANG || cb == GLAY_STYLED_CB_IMAGE || cb == GLAY_STYLED_CB_HTML_RENDERING ||
        cb == GLAY_STYLED_CB_STYLE_WITH_PARENTS || cb == GLAY_STYLED_CB_CONTAINERS || cb == GLAY_STYLED_CB_CONTAINER_READS ||
        cb == GLAY_STYLED_CB_CONTAINER_STYLE || cb == GLAY_STYLED_CB_FEATURE_VALUES || cb == GLAY_STYLED_CB_MEDIA_ASSUMED ||
        cb == GLAY_STYLED_CB_URL_SHAPE || cb == GLAY_STYLED_CB_ELEMENT_NAME || cb == GLAY_STYLED_CB_TOP_LAYER ||
        cb == GLAY_STYLED_CB_IMPLICIT_ANCHOR || cb == GLAY_STYLED_CB_TREE_SCOPE_PARENT ||
        cb == GLAY_STYLED_CB_POSITION_OPTION_STYLE || cb == GLAY_STYLED_CB_POSITION_OPTION ||
        cb == GLAY_STYLED_CB_HIGHLIGHT_STYLE || cb == GLAY_STYLED_CB_ANONYMOUS_STYLE ||
        cb == GLAY_STYLED_CB_CELL_SPANS || cb == GLAY_STYLED_CB_IMAGE_ALPHA || cb == GLAY_STYLED_CB_PAGE_STYLE ||
        cb == GLAY_STYLED_CB_PAGE_DESCRIPTOR || cb == GLAY_STYLED_CB_LINK_TARGET ||
        cb == GLAY_STYLED_CB_MATH_ATTRIBUTE || cb == GLAY_STYLED_CB_MATH_LENGTH || cb == GLAY_STYLED_CB_VIEWPORT ||
        cb == GLAY_STYLED_CB_FRAGMENT_STYLE || cb == GLAY_STYLED_CB_STYLE_IN_FRAGMENTS || cb == GLAY_STYLED_CB_FRAGMENTS_ALIKE || cb == GLAY_STYLED_CB_SCROLL_TARGET || cb == GLAY_STYLED_CB_SCROLL_STATES ||
        cb == GLAY_STYLED_CB_STATE_STYLE) {
      continue; // optional: without replaced no element is replaced; html_name only quirks mode needs, counter_style
                // only a counter style other than decimal; without lang no text has a known language; without image
                // an image in generated content is refused; without html_rendering no element has those rules;
                // without style_with_parents what inherits from a ::first-line or a box around a ::first-letter is refused;
                // without the container callbacks a query container is refused; without feature_values a
                // font-variant-alternates function is; without media_assumed no media query is a guess; without
                // url_shape an offset-path url() is refused; without element_name no element is an SVG svg; without
                // top_layer nothing is in the top layer; without implicit_anchor no element has an implicit anchor
                // element; without tree_scope_parent only the document's anchor names cross tree scopes; without
                // position_option_style a box with position options is refused; without position_option none is
                // recorded; without highlight_style a painter is told there are no highlight styles;
                // without anonymous_style an image in a flex or grid pseudo-element is refused; without cell_spans a
                // cell spans one row and column; without image_alpha an image is refused as a shape; without page_style
                // a layout in pages is; without page_descriptor a page has the caller's size; without link_target a
                // cross-reference is refused; without the two for MathML a formula has no attributes; without viewport
                // the viewport units of pages are what the caller made them;
                // without fragment_style continue: fragments is refused, and without style_in_fragments boxes of it that
                // differ in what is in them; without fragments_alike more of them are taken to
    }
    if (!glay_styled_tree_has(tree, cb)) {
      return fail(error, GLAY_ERR_UNSUPPORTED, "The styled tree lacks a callback a layout needs", callback_names[i]);
    }
  }
  if (glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_ATTRIBUTE) != glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_LENGTH)) {
    // One without the other would lay a formula out with some of its attributes.
    return fail(error, GLAY_ERR_UNSUPPORTED, "The styled tree has one of the two callbacks for MathML's attributes and not the other",
        glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_LENGTH) ? "math_attribute" : "math_length");
  }
  return GLAY_OK;
}

// GLAY_Replaced as first published ends after `version`.
#define REPLACED_SIZE_V1 (offsetof(GLAY_Replaced, version) + sizeof(uint64_t))

static bool ratio_side_ok(double v) {
  return __builtin_isfinite(v) && v > 0.0;
}

GLAY_Result glay_replaced_check(const GLAY_Replaced * replaced, GLAY_Error * error) {
  if (!replaced) {
    return fail(error, GLAY_ERR_INVALID, "No replaced measurement was given", NULL);
  }
  if (replaced->size < REPLACED_SIZE_V1) {
    return fail(error, GLAY_ERR_INVALID, "The replaced measurement's size is below the struct's", "size");
  }
  if (replaced->has_natural_width && glay_unit_cmp(replaced->natural_width, glay_unit_zero()) < 0) {
    return fail(error, GLAY_ERR_INVALID, "A natural width is negative", "natural_width");
  }
  if (replaced->has_natural_height && glay_unit_cmp(replaced->natural_height, glay_unit_zero()) < 0) {
    return fail(error, GLAY_ERR_INVALID, "A natural height is negative", "natural_height");
  }
  if (replaced->has_natural_ratio) {
    if (!ratio_side_ok(replaced->ratio_width)) {
      return fail(error, GLAY_ERR_INVALID, "A natural ratio's width is not finite and above 0", "ratio_width");
    }
    if (!ratio_side_ok(replaced->ratio_height)) {
      return fail(error, GLAY_ERR_INVALID, "A natural ratio's height is not finite and above 0", "ratio_height");
    }
  }
  // The fields added after `version`, each read only when the caller's size reaches it.
#define REPLACED_HAS(field) (replaced->size >= offsetof(GLAY_Replaced, field) + sizeof replaced->field)
  if (REPLACED_HAS(baseline) && replaced->has_baseline && glay_unit_cmp(replaced->baseline, glay_unit_zero()) < 0) {
    return fail(error, GLAY_ERR_INVALID, "A baseline is negative", "baseline");
  }
  if (REPLACED_HAS(resolution) && replaced->has_resolution && !ratio_side_ok(replaced->resolution)) {
    return fail(error, GLAY_ERR_INVALID, "An image resolution is not finite and above 0", "resolution");
  }
  if (REPLACED_HAS(frame_height) && replaced->has_frame_size &&
      (glay_unit_cmp(replaced->frame_width, glay_unit_zero()) < 0 || glay_unit_cmp(replaced->frame_height, glay_unit_zero()) < 0)) {
    return fail(error, GLAY_ERR_INVALID, "A frame's internal layout size is negative",
        glay_unit_cmp(replaced->frame_width, glay_unit_zero()) < 0 ? "frame_width" : "frame_height");
  }
#undef REPLACED_HAS
  return GLAY_OK;
}


GLAY_Result glay_change_check(const GLAY_StyledTree * tree, const GLAY_Change * change, GLAY_Error * error) {
  if (!change) {
    return fail(error, GLAY_ERR_INVALID, "No change was given", NULL);
  }
  uint32_t r = change->reasons;
  if (r == 0) {
    return fail(error, GLAY_ERR_INVALID, "A change has no reason", "reasons");
  }
  if ((r & ~(uint32_t)GLAY_CHANGE_ALL) != 0) {
    return fail(error, GLAY_ERR_INVALID, "A change has a reason bit that is not defined", "reasons");
  }
  if ((r & GLAY_CHANGE_ENVIRONMENT) != 0) {
    if (r != GLAY_CHANGE_ENVIRONMENT) {
      return fail(error, GLAY_ERR_INVALID, "An environment change stands alone, with no other reason", "reasons");
    }
    if (change->node) {
      return fail(error, GLAY_ERR_INVALID, "An environment change names no node", "node");
    }
    return GLAY_OK;
  }
  if (!change->node) {
    return fail(error, GLAY_ERR_INVALID, "A change other than the environment names its node", "node");
  }
  GLAY_Result checked = glay_styled_tree_check(tree, error);
  if (checked != GLAY_OK) {
    return checked;
  }
  GLAY_NodeKind kind = tree->kind(tree->user, change->node);
  if (kind != GLAY_NODE_ELEMENT && kind != GLAY_NODE_TEXT) {
    return fail(error, GLAY_ERR_INVALID, "The tree says the changed node is neither an element nor text", "node");
  }
  if (kind == GLAY_NODE_TEXT && r != GLAY_CHANGE_TEXT) {
    return fail(error, GLAY_ERR_INVALID, "A text node changes only by its text", "reasons");
  }
  if (kind == GLAY_NODE_ELEMENT && (r & GLAY_CHANGE_TEXT) != 0) {
    return fail(error, GLAY_ERR_INVALID, "A text change names a text node, not an element", "reasons");
  }
  return GLAY_OK;
}
