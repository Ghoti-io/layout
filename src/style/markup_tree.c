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
 * The styled tree of a Markup document (markup_tree.h).
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include "../flow/flow_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/markup_tree.h>
#include <ghoti.io/markup/css/css_atrule_set.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_container.h>
#include <ghoti.io/markup/css/css_cssom_computed.h>
#include <ghoti.io/markup/css/css_cssom_document.h>
#include <ghoti.io/markup/css/css_svg_shape.h>
#include <ghoti.io/markup/css/css_html_hints.h>
#include <ghoti.io/markup/css/css_html_ua.h>
#include <ghoti.io/markup/css/css_markup.h>
#include <ghoti.io/markup/css/css_selector.h>
#include <ghoti.io/markup/css/css_sheet.h>

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct GLAY_MarkupTree {
  GLAY_StyledTree table; // first, so the table's `user` is the adapter
  const GLAY_Allocator * allocator;
  GMARK_CSSOM_Document * document;
  const GMARK_Tree_Document * tree;
  const GMARK_Tree_Node * root; // NULL: the document element, read at each call
  GMARK_Tree_Flat * flat; // the tree laid out: shadow trees, their slots and what is assigned to them
  GLAY_MarkupReplacedFn replaced;
  void * replaced_user;
  GLAY_MarkupImageFn image;
  void * image_user;
  GLAY_MarkupHtmlRenderingFn html_rendering;
  void * html_rendering_user;
  GLAY_MarkupTopLayerFn top_layer;
  void * top_layer_user;
  GLAY_MarkupImplicitAnchorFn implicit_anchor;
  void * implicit_anchor_user;
  GLAY_MarkupImageAlphaFn image_alpha;
  void * image_alpha_user;
  GMARK_CSS_Status last_status;
  char * shape_path; // the last url_shape()'s path data, the document's allocator's; NULL none
  // Container queries (only with a registry): the conditions the adapter gave the document and the ones it had
  // before (a reference of the adapter's each), what they are made of, the document's own container interface whose
  // computed styles the adapter's reads, and layout's answers.
  const GMARK_CSS_Registry * registry;
  // The options of the conditions the document had (gmark_css_conditions_options() of `previous`, whose pointers live as
  // long as it does): what the adapter's are made of when the caller gives none, and the element interface when the
  // caller's name none.
  GMARK_CSS_Conditions_Options document_options;
  GMARK_CSS_Conditions_Options base;
  bool has_base;
  GMARK_CSS_Conditions * installed;
  GMARK_CSS_Conditions * previous;
  GMARK_CSS_Container_Interface document_ci;
  const GMARK_CSS_Compute_Context * page_context; // what the last page context was computed in (the document's; cb_page_style())
  uint64_t viewports; // how often cb_viewport() changed what the document's styles are computed for
  GLAY_ContainerSource source;
  bool bound;
  bool source_gone; // the source was destroyed: what was computed without one is computed again with the next
  // Scroll state (markup_tree.h): for each element and pseudo-element a style asked about or layout reported, the
  // states it was answered and those of the last layout; a hash table of `marks_cap` (a power of two) slots.
  struct Mark * marks;
  size_t marks_count, marks_cap;
  bool marks_lost; // an ask could not be kept
};

typedef struct Mark {
  const GMARK_Tree_Node * node; // NULL: the slot is free
  int pseudo;
  uint32_t states, next; // GLAY_SCROLL_* bits: what holds, and what the layout being reported finds
  bool asked;
} Mark;

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

// ---- scroll state ----

static size_t mark_slot(const Mark * marks, size_t cap, const GMARK_Tree_Node * node, int pseudo) {
  size_t h = ((size_t)((uintptr_t)node >> 4) * 31 + (size_t)pseudo) & (cap - 1);
  while (marks[h].node && (marks[h].node != node || marks[h].pseudo != pseudo)) {
    h = (h + 1) & (cap - 1);
  }
  return h;
}

// The mark of (node, pseudo), made if there is none; NULL without memory.
static Mark * mark_of(GLAY_MarkupTree * a, const GMARK_Tree_Node * node, int pseudo) {
  if (a->marks_count * 2 >= a->marks_cap) {
    const size_t cap = a->marks_cap ? a->marks_cap * 2 : 32;
    Mark * grown = cap > SIZE_MAX / sizeof *grown ? NULL : (Mark *)a->allocator->malloc_fn(a->allocator->ctx, cap * sizeof *grown);
    if (!grown) {
      return NULL;
    }
    memset(grown, 0, cap * sizeof *grown);
    for (size_t i = 0; i < a->marks_cap; i++) {
      if (a->marks[i].node) {
        grown[mark_slot(grown, cap, a->marks[i].node, a->marks[i].pseudo)] = a->marks[i];
      }
    }
    a->allocator->free_fn(a->allocator->ctx, a->marks);
    a->marks = grown;
    a->marks_cap = cap;
  }
  Mark * m = &a->marks[mark_slot(a->marks, a->marks_cap, node, pseudo)];
  if (!m->node) {
    m->node = node;
    m->pseudo = pseudo;
    a->marks_count++;
  }
  return m;
}

// The GMARK_CSS_STATE_* bits of GLAY_SCROLL_* bits.
static uint64_t markup_states(uint32_t states) {
  return (states & GLAY_SCROLL_TARGET_CURRENT ? GMARK_CSS_STATE_TARGET_CURRENT : 0) |
      (states & GLAY_SCROLL_TARGET_BEFORE ? GMARK_CSS_STATE_TARGET_BEFORE : 0) |
      (states & GLAY_SCROLL_TARGET_AFTER ? GMARK_CSS_STATE_TARGET_AFTER : 0) |
      (states & GLAY_SCROLL_ENABLED ? GMARK_CSS_STATE_ENABLED : 0) | (states & GLAY_SCROLL_DISABLED ? GMARK_CSS_STATE_DISABLED : 0);
}

static uint64_t ask_state(GLAY_MarkupTree * a, const GMARK_Tree_Node * node, GLAY_Pseudo pseudo) {
  Mark * m = mark_of(a, node, (int)pseudo);
  if (!m) {
    a->marks_lost = true;
    return 0;
  }
  m->asked = true;
  return markup_states(m->states);
}

uint64_t glay_markup_tree_state(GLAY_MarkupTree * adapter, const GMARK_Tree_Node * element) {
  return adapter && element ? ask_state(adapter, element, GLAY_PSEUDO_NONE) : 0;
}

uint64_t glay_markup_tree_pseudo_state(GLAY_MarkupTree * adapter, const GMARK_Tree_Node * element,
    const GMARK_CSS_Selector_List * pseudo, size_t links) {
  char * text = NULL;
  size_t length = 0;
  uint64_t states = 0;
  if (!adapter || !element || !pseudo || !links || !pseudo->count || !pseudo->complex[0].compound_count ||
      links != pseudo->complex[0].compounds[0].simple_count) {
    return 0;
  }
  if (gmark_css_selector_serialize_buffer(pseudo, NULL, &text, &length) != GMARK_CSS_OK) {
    adapter->marks_lost = true;
    return 0;
  }
  for (int p = GLAY_PSEUDO_NONE + 1; p < GLAY_PSEUDO_PAGE; p++) {
    size_t n = 0;
    const char * s = glay__pseudo_selector((GLAY_Pseudo)p, &n);
    if (s && n == length && memcmp(s, text, n) == 0) {
      states = ask_state(adapter, element, (GLAY_Pseudo)p);
      break;
    }
  }
  gmark_css_selector_buffer_free(NULL, text);
  return states;
}

static GLAY_Result cb_scroll_states(void * user, const GLAY_ScrollControl * controls, size_t count, bool * restyled,
    GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  bool changed = false;
  *restyled = false;
  for (size_t i = 0; i < a->marks_cap; i++) {
    a->marks[i].next = 0;
  }
  for (size_t i = 0; i < count; i++) {
    const GLAY_Pseudo p = controls[i].pseudo;
    if (p == GLAY_PSEUDO_COLUMN_SCROLL_MARKER || p == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER) {
      continue; // (state_style)
    }
    Mark * m = mark_of(a, (const GMARK_Tree_Node *)controls[i].node, (int)p);
    if (!m) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping scroll states", NULL);
    }
    m->next = controls[i].states;
  }
  if (a->marks_lost) {
    a->marks_lost = false;
    return fail(error, GLAY_ERR_OOM, "Out of memory answering a scroll state", NULL);
  }
  for (size_t i = 0; i < a->marks_cap; i++) {
    changed = changed || (a->marks[i].asked && a->marks[i].states != a->marks[i].next);
    a->marks[i].states = a->marks[i].next;
  }
  if (changed) {
    gmark_cssom_document_containers_changed(a->document);
    *restyled = true;
  }
  return GLAY_OK;
}

static GLAY_Result cb_state_style(void * user, GLAY_Node element, GLAY_Pseudo pseudo, uint32_t states,
    GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error);
static GLAY_Node cb_scroll_target(void * user, GLAY_Node element);

GLAY_Result glay_result_from_markup_status(GMARK_CSS_Status status) {
  switch (status) {
  case GMARK_CSS_OK: return GLAY_OK;
  case GMARK_CSS_E_INVALID: return GLAY_ERR_INVALID;
  case GMARK_CSS_E_OOM: return GLAY_ERR_OOM;
  case GMARK_CSS_E_UNSUPPORTED: return GLAY_ERR_UNSUPPORTED;
  case GMARK_CSS_E_LIMIT_ATOMS:
  case GMARK_CSS_E_LIMIT_CANDIDATES:
  case GMARK_CSS_E_LIMIT_COLOR_NESTING:
  case GMARK_CSS_E_LIMIT_CONDITION_DEPTH:
  case GMARK_CSS_E_LIMIT_CONDITIONS:
  case GMARK_CSS_E_LIMIT_CONTAINER:
  case GMARK_CSS_E_LIMIT_CSSOM:
  case GMARK_CSS_E_LIMIT_CUSTOM_PROPERTIES:
  case GMARK_CSS_E_LIMIT_CUSTOM_VALUE:
  case GMARK_CSS_E_LIMIT_DECLARATIONS:
  case GMARK_CSS_E_LIMIT_DECODED:
  case GMARK_CSS_E_LIMIT_DEFINITION:
  case GMARK_CSS_E_LIMIT_DEFINITION_DEPTH:
  case GMARK_CSS_E_LIMIT_DEFINITION_NODES:
  case GMARK_CSS_E_LIMIT_DEPTH:
  case GMARK_CSS_E_LIMIT_DESCRIPTORS:
  case GMARK_CSS_E_LIMIT_ELEMENTS:
  case GMARK_CSS_E_LIMIT_ERRORS:
  case GMARK_CSS_E_LIMIT_FUNCTION_NODES:
  case GMARK_CSS_E_LIMIT_GROUP:
  case GMARK_CSS_E_LIMIT_INPUT:
  case GMARK_CSS_E_LIMIT_LAYER_DEPTH:
  case GMARK_CSS_E_LIMIT_LAYERS:
  case GMARK_CSS_E_LIMIT_LIST:
  case GMARK_CSS_E_LIMIT_MATCH_MEMO:
  case GMARK_CSS_E_LIMIT_MATCH_WORK:
  case GMARK_CSS_E_LIMIT_MATH_NODES:
  case GMARK_CSS_E_LIMIT_OUTPUT:
  case GMARK_CSS_E_LIMIT_REGISTRY:
  case GMARK_CSS_E_LIMIT_RULE_NESTING:
  case GMARK_CSS_E_LIMIT_RULES:
  case GMARK_CSS_E_LIMIT_SELECTOR_COMPONENTS:
  case GMARK_CSS_E_LIMIT_SELECTOR_DEPTH:
  case GMARK_CSS_E_LIMIT_SELECTOR_LIST:
  case GMARK_CSS_E_LIMIT_SHEET_SIZE:
  case GMARK_CSS_E_LIMIT_STOPS:
  case GMARK_CSS_E_LIMIT_TOKENS:
  case GMARK_CSS_E_LIMIT_WORK:
    return GLAY_ERR_LIMIT;
  default:
    // A defect of markup (E_INTERNAL), or a status no read of a computed style can return (a CSSOM exception,
    // a grammar error): either way not the caller's input.
    return GLAY_ERR_INTERNAL;
  }
}

// Fail with what markup said, keeping its status.
static GLAY_Result markup_failed(GLAY_MarkupTree * a, GMARK_CSS_Status status, GLAY_Error * error) {
  a->last_status = status;
  GLAY_Result r = glay_result_from_markup_status(status);
  const char * message = "markup failed to give a computed style";
  switch (r) {
  case GLAY_ERR_OOM: message = "Out of memory in markup reading a computed style"; break;
  case GLAY_ERR_LIMIT: message = "A limit of markup's stopped a computed style"; break;
  case GLAY_ERR_UNSUPPORTED: message = "markup cannot compute a style here (the CSSOM document has no element interface, or a value needs what its environment lacks)"; break;
  case GLAY_ERR_INVALID: message = "markup refused the element (the CSSOM document is not over this tree?)"; break;
  default: break;
  }
  return fail(error, r == GLAY_OK ? GLAY_ERR_INTERNAL : r, message, "markup");
}

// Whether a Markup node is a node of the styled tree.
static bool visible(const GMARK_Tree_Node * n) {
  switch (gmark_tree_node_kind(n)) {
  case GMARK_TREE_KIND_ELEMENT:
  case GMARK_TREE_KIND_TEXT:
  case GMARK_TREE_KIND_CDATA:
  case GMARK_TREE_KIND_ENTITY_REFERENCE:
    return true;
  default:
    return false;
  }
}

static const GMARK_Tree_Node * skip_hidden(GMARK_Tree_Flat * flat, const GMARK_Tree_Node * n) {
  while (n && !visible(n)) {
    n = gmark_tree_flat_next_sibling(flat, n);
  }
  return n;
}

static const GMARK_Tree_Node * root_of(const GLAY_MarkupTree * a) {
  return a->root ? a->root : gmark_tree_document_element(a->tree);
}

static GLAY_Node cb_root(void * user) {
  return root_of((const GLAY_MarkupTree *)user);
}

static GLAY_Node cb_parent(void * user, GLAY_Node node) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)node;
  if (!n || n == root_of(a)) {
    return NULL;
  }
  const GMARK_Tree_Node * p = gmark_tree_flat_parent(a->flat, n);
  return p && gmark_tree_node_kind(p) == GMARK_TREE_KIND_ELEMENT ? p : NULL;
}

static GLAY_Node cb_first_child(void * user, GLAY_Node node) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)node;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return NULL;
  }
  return skip_hidden(a->flat, gmark_tree_flat_first_child(a->flat, n));
}

static GLAY_Node cb_next_sibling(void * user, GLAY_Node node) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)node;
  if (!n || n == root_of(a)) {
    return NULL; // the root's siblings are outside the laid-out tree
  }
  return skip_hidden(a->flat, gmark_tree_flat_next_sibling(a->flat, n));
}

static GLAY_NodeKind cb_kind(void * user, GLAY_Node node) {
  (void)user;
  switch (gmark_tree_node_kind((const GMARK_Tree_Node *)node)) {
  case GMARK_TREE_KIND_ELEMENT: return GLAY_NODE_ELEMENT;
  case GMARK_TREE_KIND_TEXT:
  case GMARK_TREE_KIND_CDATA:
  case GMARK_TREE_KIND_ENTITY_REFERENCE:
    return GLAY_NODE_TEXT;
  default:
    return (GLAY_NodeKind)0; // not a node of this tree
  }
}

// The selector markup takes for a pseudo-element, and its length; NULL for none.
const char * glay__pseudo_selector(GLAY_Pseudo pseudo, size_t * length) {
  const char * s = NULL;
  switch (pseudo) {
  case GLAY_PSEUDO_NONE: s = NULL; break;
  case GLAY_PSEUDO_BEFORE: s = "::before"; break;
  case GLAY_PSEUDO_AFTER: s = "::after"; break;
  case GLAY_PSEUDO_MARKER: s = "::marker"; break;
  case GLAY_PSEUDO_BACKDROP: s = "::backdrop"; break;
  case GLAY_PSEUDO_FIRST_LETTER: s = "::first-letter"; break;
  case GLAY_PSEUDO_FIRST_LINE: s = "::first-line"; break;
  case GLAY_PSEUDO_BEFORE_MARKER: s = "::before::marker"; break;
  case GLAY_PSEUDO_AFTER_MARKER: s = "::after::marker"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT: s = "::details-content"; break;
  case GLAY_PSEUDO_DEFAULT_SUMMARY:
  case GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER: s = NULL; break; // not a selector: default_summary()
  case GLAY_PSEUDO_DETAILS_CONTENT_BEFORE: s = "::details-content::before"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_AFTER: s = "::details-content::after"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_MARKER: s = "::details-content::marker"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER: s = "::details-content::before::marker"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER: s = "::details-content::after::marker"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE: s = "::details-content::first-line"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER: s = "::details-content::first-letter"; break;
  case GLAY_PSEUDO_SCROLL_MARKER_GROUP: s = "::scroll-marker-group"; break;
  case GLAY_PSEUDO_SCROLL_MARKER: s = "::scroll-marker"; break;
  case GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START: s = "::scroll-button(block-start)"; break;
  case GLAY_PSEUDO_SCROLL_BUTTON_INLINE_START: s = "::scroll-button(inline-start)"; break;
  case GLAY_PSEUDO_SCROLL_BUTTON_INLINE_END: s = "::scroll-button(inline-end)"; break;
  case GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END: s = "::scroll-button(block-end)"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP: s = "::details-content::scroll-marker-group"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER: s = "::details-content::scroll-marker"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_START: s = "::details-content::scroll-button(block-start)"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_START: s = "::details-content::scroll-button(inline-start)"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_END: s = "::details-content::scroll-button(inline-end)"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END: s = "::details-content::scroll-button(block-end)"; break;
  case GLAY_PSEUDO_COLUMN: s = "::column"; break;
  case GLAY_PSEUDO_COLUMN_SCROLL_MARKER: s = "::column::scroll-marker"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_COLUMN: s = "::details-content::column"; break;
  case GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER: s = "::details-content::column::scroll-marker"; break;
  case GLAY_PSEUDO_FOOTNOTE_CALL: s = "::footnote-call"; break;
  case GLAY_PSEUDO_FOOTNOTE_MARKER: s = "::footnote-marker"; break;
  case GLAY_PSEUDO_PAGE:
  case GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER:
  case GLAY_PSEUDO_PAGE_TOP_LEFT:
  case GLAY_PSEUDO_PAGE_TOP_CENTER:
  case GLAY_PSEUDO_PAGE_TOP_RIGHT:
  case GLAY_PSEUDO_PAGE_TOP_RIGHT_CORNER:
  case GLAY_PSEUDO_PAGE_RIGHT_TOP:
  case GLAY_PSEUDO_PAGE_RIGHT_MIDDLE:
  case GLAY_PSEUDO_PAGE_RIGHT_BOTTOM:
  case GLAY_PSEUDO_PAGE_BOTTOM_RIGHT_CORNER:
  case GLAY_PSEUDO_PAGE_BOTTOM_RIGHT:
  case GLAY_PSEUDO_PAGE_BOTTOM_CENTER:
  case GLAY_PSEUDO_PAGE_BOTTOM_LEFT:
  case GLAY_PSEUDO_PAGE_BOTTOM_LEFT_CORNER:
  case GLAY_PSEUDO_PAGE_LEFT_BOTTOM:
  case GLAY_PSEUDO_PAGE_LEFT_MIDDLE:
  case GLAY_PSEUDO_PAGE_LEFT_TOP:
  case GLAY_PSEUDO_PAGE_FOOTNOTES: s = NULL; break; // at-rules, not selectors
  }
  *length = s ? strlen(s) : 0;
  return s;
}

static const char * html_local(const GMARK_Tree_Node * n);

// Whether `n` is an HTML details, the one element with a ::details-content and a default summary (the HTML Standard's
// rendering, "The details and summary elements").
static bool html_details(const GMARK_Tree_Node * n) {
  const char * name = html_local(n);
  return name && strcmp(name, "details") == 0;
}

// Whether `pseudo` is a ::details-content or one of its pseudo-elements, which only an HTML details has.
static bool details_content(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_DETAILS_CONTENT || (pseudo >= GLAY_PSEUDO_DETAILS_CONTENT_BEFORE && pseudo <= GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER) ||
      (pseudo >= GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP && pseudo <= GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END) ||
      pseudo == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER;
}

// Whether no element has a style for `pseudo`: a page's boxes, whose styles are not an element's.
static bool never_styled(GLAY_Pseudo pseudo) {
  return pseudo >= GLAY_PSEUDO_PAGE;
}

/* The style layout is handed for one the document made: the one it is drawn with, where `:visited` rules give colors
   (gmark_css_computed_painted()). Nothing layout answers is read by the page, so it may say what was visited. */
static GMARK_CSS_Computed_Style * drawn(GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Computed_Style * p = gmark_css_computed_painted(s);
  if (p == s) {
    return s;
  }
  GMARK_CSS_Computed_Style * kept = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(p));
  gmark_css_computed_free(s);
  return kept;
}

// The default summary of a details, or its ::marker: markup styles it apart from any selector
// (gmark_cssom_document_html_default_summary_style()), from the details and its `open` attribute. Its version is made
// from the details' style's and its ::details-content's, which together move whenever either of those does: the
// ::details-content's moves with the `open` attribute (its `content-visibility`), the details' with what it inherits.
static GLAY_Result default_summary(GLAY_MarkupTree * a, const GMARK_Tree_Node * n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error * error) {
  const void * handle = gmark_css_markup_handle(n);
  uint64_t vd = 0, vs = 0;
  *out = NULL;
  *version = 0;
  if (!html_details(n)) {
    return GLAY_OK;
  }
  GMARK_CSS_Status st = gmark_cssom_document_computed_style_version(a->document, handle, NULL, 0, &vd);
  if (st == GMARK_CSS_OK) {
    st = gmark_cssom_document_computed_style_version(a->document, handle, "::details-content", 17, &vs);
  }
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  const char * marker = pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER ? "::marker" : NULL;
  GMARK_CSS_Computed_Style * s = NULL;
  st = gmark_cssom_document_html_default_summary_style(a->document, handle, marker, marker ? 8 : 0, &s);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  if (s) {
    // A mix of the two that is never 0 (0 is "no style"); the marker's differs from the summary's.
    uint64_t v = (vd * UINT64_C(0x9E3779B97F4A7C15)) ^ (vs + UINT64_C(0x632BE59BD9B4E019)) ^ (marker ? UINT64_C(0x5851F42D4C957F2D) : 0);
    *version = v ? v : 1;
  }
  *out = drawn(s);
  return GLAY_OK;
}

static GLAY_Node cb_implicit_anchor(void * user, GLAY_Node element) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  return (GLAY_Node)a->implicit_anchor(a->implicit_anchor_user, (const GMARK_Tree_Node *)element);
}

/* The pseudo-element selector position options are asked of: none for a default summary, which no author styles with
   them. False: the box has none. */
static bool option_selector(GLAY_Pseudo pseudo, const char ** selector, size_t * length) {
  *selector = NULL;
  *length = 0;
  if ((int)pseudo < (int)GLAY_PSEUDO_NONE || (int)pseudo > (int)GLAY_PSEUDO_LAST ||
      pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY || pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER || never_styled(pseudo)) {
    return false;
  }
  *selector = glay__pseudo_selector(pseudo, length);
  return true;
}

static GLAY_Result cb_position_option_style(void * user, GLAY_Node element, GLAY_Pseudo pseudo, size_t option,
    const GMARK_CSS_Flow * containing_flow, GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const char * selector;
  size_t length;
  *out = NULL;
  if (!option_selector(pseudo, &selector, &length)) {
    return GLAY_OK;
  }
  GMARK_CSS_Status st = gmark_cssom_document_position_option_style(a->document,
      gmark_css_markup_handle((const GMARK_Tree_Node *)element), selector, length,
      option == GLAY_POSITION_OPTION_NONE ? GMARK_CSS_POSITION_OPTION_NONE : option, containing_flow, out);
  if (st == GMARK_CSS_OK) {
    *out = drawn(*out);
  }
  return st == GMARK_CSS_OK ? GLAY_OK : markup_failed(a, st, error);
}

static GLAY_Result cb_position_option(void * user, GLAY_Node element, GLAY_Pseudo pseudo, size_t * option, bool * changed,
    GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const char * selector;
  size_t length, index = GMARK_CSS_POSITION_OPTION_NONE;
  *option = GLAY_POSITION_OPTION_NONE;
  *changed = false;
  if (!option_selector(pseudo, &selector, &length)) {
    return GLAY_OK;
  }
  GMARK_CSS_Status st = gmark_cssom_document_position_option(a->document,
      gmark_css_markup_handle((const GMARK_Tree_Node *)element), selector, length, &index, changed);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  *option = index == GMARK_CSS_POSITION_OPTION_NONE ? GLAY_POSITION_OPTION_NONE : index;
  return GLAY_OK;
}

static GLAY_Node cb_top_layer(void * user, size_t index) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  return a->top_layer(a->top_layer_user, index);
}

static bool in_top_layer(const GLAY_MarkupTree * a, const GMARK_Tree_Node * n) {
  const GMARK_Tree_Node * at;
  if (!a->top_layer) {
    return false;
  }
  for (size_t i = 0; (at = a->top_layer(a->top_layer_user, i)) != NULL; i++) {
    if (at == n) {
      return true;
    }
  }
  return false;
}

/* The pseudo-elements that are nothing where nothing declares for them: a ::before, ::after or ::scroll-button() whose
   `content` is `normal` makes no box (CSS Generated Content 3, CSS Overflow 5), and a ::first-line or ::first-letter with no
   declaration changes nothing. Every scroll container is asked about its four buttons. */
static bool nothing_undeclared(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_AFTER || pseudo == GLAY_PSEUDO_FIRST_LINE ||
      pseudo == GLAY_PSEUDO_FIRST_LETTER ||
      (pseudo >= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START && pseudo <= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END);
}

static GLAY_Result cb_style(void * user, GLAY_Node element, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!out || !version) {
    return fail(error, GLAY_ERR_INVALID, "A style read needs an output and a version", NULL);
  }
  if ((int)pseudo < (int)GLAY_PSEUDO_NONE || (int)pseudo > (int)GLAY_PSEUDO_LAST) {
    return fail(error, GLAY_ERR_INVALID, "A pseudo-element kind is outside the enumeration", "pseudo");
  }
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A style is asked of an element, and this node is not one", "node");
  }
  if (pseudo == GLAY_PSEUDO_BACKDROP && !in_top_layer(a, n)) {
    // A ::backdrop exists only for an element in the top layer (CSS Positioned Layout 4), which is the caller's state;
    // markup styles a ::backdrop of any element.
    *out = NULL;
    *version = 0;
    return GLAY_OK;
  }
  if (pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY || pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER) {
    return default_summary(a, n, pseudo, out, version, error);
  }
  if (never_styled(pseudo) || (details_content(pseudo) && !html_details(n))) {
    *out = NULL; // only an HTML details has a ::details-content
    *version = 0;
    return GLAY_OK;
  }
  size_t length = 0;
  const char * selector = glay__pseudo_selector(pseudo, &length);
  const void * handle = gmark_css_markup_handle(n);
  uint64_t v = 0;
  GMARK_CSS_Status st;
  if (nothing_undeclared(pseudo)) {
    // Most elements have none of these, and their styles would be made and hashed only to be put away.
    bool declared = false;
    // A ::scroll-button() is asked about its `content` alone: the user-agent sheet declares its look for all of them.
    st = pseudo >= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START && pseudo <= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END
        ? gmark_cssom_document_pseudo_element_content_declared(a->document, handle, selector, length, &declared)
        : gmark_cssom_document_pseudo_element_declared(a->document, handle, selector, length, &declared);
    if (st != GMARK_CSS_OK) {
      return markup_failed(a, st, error);
    }
    if (!declared) {
      *out = NULL;
      *version = 0;
      return GLAY_OK;
    }
  }
  st = gmark_cssom_document_computed_style_version(a->document, handle, selector, length, &v);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  GMARK_CSS_Computed_Style * s = NULL;
  st = gmark_cssom_document_computed_style(a->document, handle, selector, length, &s);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  // Version 0 is "no style": the two reads must agree, with nothing changed between them.
  if ((v == 0) != (s == NULL)) {
    gmark_css_computed_free(s);
    return fail(error, GLAY_ERR_INTERNAL, "markup's style and its version disagree on whether there is a style", "markup");
  }
  if (!s && pseudo == GLAY_PSEUDO_NONE) {
    return fail(error, GLAY_ERR_INVALID, "markup says the element is not rendered (its element_state), so it is not laid out", "element_state");
  }
  *out = drawn(s);
  *version = v;
  return GLAY_OK;
}

// CSSOM's "serialize an identifier" of the UTF-8 `name`, into `out` of `cap` bytes (not NUL-terminated); the length it
// takes, which is more than `cap` where the room is short.
static size_t serialize_ident(const char * name, size_t length, char * out, size_t cap) {
  size_t n = 0;
  static const char hex[] = "0123456789abcdef";
#define PUT(ch) \
  do { \
    if (n < cap) { \
      out[n] = (char)(ch); \
    } \
    n++; \
  } while (0)
  for (size_t i = 0; i < length; i++) {
    unsigned char ch = (unsigned char)name[i];
    bool digit = ch >= '0' && ch <= '9';
    if (ch == 0) {
      // U+FFFD
      PUT(0xEF);
      PUT(0xBF);
      PUT(0xBD);
    }
    else if ((ch >= 1 && ch <= 0x1F) || ch == 0x7F || (digit && (i == 0 || (i == 1 && name[0] == '-')))) {
      // a code point escape, with the space that ends it
      PUT('\\');
      if (ch >= 0x10) {
        PUT(hex[ch >> 4]);
      }
      PUT(hex[ch & 15]);
      PUT(' ');
    }
    else if (ch == '-' && length == 1) {
      PUT('\\');
      PUT('-');
    }
    else if (ch >= 0x80 || ch == '-' || ch == '_' || digit || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
      PUT(ch);
    }
    else {
      PUT('\\');
      PUT(ch);
    }
  }
#undef PUT
  return n;
}

// `::highlight(name)` and the others' selectors: in `buffer`, which the caller frees, of `*length` bytes; NULL when out of memory.
static char * highlight_selector(const GLAY_MarkupTree * a, GLAY_Highlight highlight, const char * name, size_t name_length,
    size_t * length) {
  static const char prefix[] = "::highlight(";
  const char * fixed = NULL;
  switch (highlight) {
  case GLAY_HIGHLIGHT_SELECTION: fixed = "::selection"; break;
  case GLAY_HIGHLIGHT_TARGET_TEXT: fixed = "::target-text"; break;
  case GLAY_HIGHLIGHT_SEARCH_TEXT: fixed = "::search-text"; break;
  case GLAY_HIGHLIGHT_SPELLING_ERROR: fixed = "::spelling-error"; break;
  case GLAY_HIGHLIGHT_GRAMMAR_ERROR: fixed = "::grammar-error"; break;
  case GLAY_HIGHLIGHT_CUSTOM: break;
  }
  size_t need = fixed ? strlen(fixed) : sizeof prefix - 1 + serialize_ident(name, name_length, NULL, 0) + 1;
  char * buffer = (char *)a->allocator->malloc_fn(a->allocator->ctx, need + 1);
  if (!buffer) {
    return NULL;
  }
  if (fixed) {
    memcpy(buffer, fixed, need);
  }
  else {
    memcpy(buffer, prefix, sizeof prefix - 1);
    serialize_ident(name, name_length, buffer + sizeof prefix - 1, need - (sizeof prefix - 1) - 1);
    buffer[need - 1] = ')';
  }
  buffer[need] = '\0';
  *length = need;
  return buffer;
}

static GLAY_Result cb_highlight_style(void * user, GLAY_Node element, GLAY_Highlight highlight, const char * name,
    size_t name_length, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!out || !version) {
    return fail(error, GLAY_ERR_INVALID, "A style read needs an output and a version", NULL);
  }
  *out = NULL;
  *version = 0;
  if ((int)highlight < (int)GLAY_HIGHLIGHT_SELECTION || (int)highlight > (int)GLAY_HIGHLIGHT_CUSTOM) {
    return fail(error, GLAY_ERR_INVALID, "A highlight kind is outside the enumeration", "highlight");
  }
  if (highlight == GLAY_HIGHLIGHT_CUSTOM && (!name || !name_length)) {
    return fail(error, GLAY_ERR_INVALID, "A ::highlight() needs the name of its highlight", "name");
  }
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A style is asked of an element, and this node is not one", "node");
  }
  size_t length = 0;
  char * selector = highlight_selector(a, highlight, name, name_length, &length);
  if (!selector) {
    return fail(error, GLAY_ERR_OOM, "Out of memory naming a highlight pseudo-element", NULL);
  }
  const void * handle = gmark_css_markup_handle(n);
  uint64_t v = 0;
  GMARK_CSS_Computed_Style * s = NULL;
  GMARK_CSS_Status st = gmark_cssom_document_computed_style_version(a->document, handle, selector, length, &v);
  if (st == GMARK_CSS_OK) {
    st = gmark_cssom_document_computed_style(a->document, handle, selector, length, &s);
  }
  a->allocator->free_fn(a->allocator->ctx, selector);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  if ((v == 0) != (s == NULL)) {
    gmark_css_computed_free(s);
    return fail(error, GLAY_ERR_INTERNAL, "markup's style and its version disagree on whether there is a style", "markup");
  }
  *out = drawn(s);
  *version = v;
  return GLAY_OK;
}

// A style made from parents layout gives (gmark_cssom_document_computed_style_with_parents()): uncached, so its version is
// the document's, which moves whenever anything it is made from may have.
static GLAY_Result cb_style_with_parents(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!out || !version) {
    return fail(error, GLAY_ERR_INVALID, "A style read needs an output and a version", NULL);
  }
  if ((int)pseudo < (int)GLAY_PSEUDO_NONE || (int)pseudo > (int)GLAY_PSEUDO_LAST) {
    return fail(error, GLAY_ERR_INVALID, "A pseudo-element kind is outside the enumeration", "pseudo");
  }
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A style is asked of an element, and this node is not one", "node");
  }
  if (!parent && !first_line_parent) {
    return cb_style(user, element, pseudo, out, version, error);
  }
  if (never_styled(pseudo) || (pseudo == GLAY_PSEUDO_BACKDROP && !in_top_layer(a, n)) ||
      (details_content(pseudo) && !html_details(n))) {
    *out = NULL; // as cb_style: only an element of the top layer has a ::backdrop, and only an HTML details a ::details-content
    *version = 0;
    return GLAY_OK;
  }
  if (pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY || pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER) {
    // As for an element: uncached, its version the document's.
    uint64_t dv = 0;
    GMARK_CSS_Computed_Style * ds = NULL;
    const char * marker = pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER ? "::marker" : NULL;
    *out = NULL;
    *version = 0;
    if (!html_details(n)) {
      return GLAY_OK;
    }
    GMARK_CSS_Status ds_st = gmark_cssom_document_computed_style_document_version(a->document, &dv);
    if (ds_st == GMARK_CSS_OK) {
      ds_st = gmark_cssom_document_html_default_summary_style_with_parents(a->document, gmark_css_markup_handle(n), marker,
          marker ? 8 : 0, parent, first_line_parent, &ds);
    }
    if (ds_st != GMARK_CSS_OK) {
      return markup_failed(a, ds_st, error);
    }
    *out = drawn(ds);
    *version = ds ? (dv ? dv : 1) : 0;
    return GLAY_OK;
  }
  size_t length = 0;
  const char * selector = glay__pseudo_selector(pseudo, &length);
  const void * handle = gmark_css_markup_handle(n);
  uint64_t v = 0;
  GMARK_CSS_Status st = gmark_cssom_document_computed_style_document_version(a->document, &v);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  GMARK_CSS_Computed_Style * s = NULL;
  st = gmark_cssom_document_computed_style_with_parents(a->document, handle, selector, length, parent, first_line_parent, &s);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  if (!s && pseudo == GLAY_PSEUDO_NONE) {
    return fail(error, GLAY_ERR_INVALID, "markup says the element is not rendered (its element_state), so it is not laid out", "element_state");
  }
  *out = drawn(s);
  *version = v;
  return GLAY_OK;
}

static GLAY_Result cb_fragment_style(void * user, GLAY_Node element, uint64_t index, GMARK_CSS_Computed_Style ** out, uint64_t * version,
    bool * inside, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_CSS_Rule_Index * rules = NULL;
  if (!out || !version || !inside || !index) {
    return fail(error, GLAY_ERR_INVALID, "A fragment box's style needs its number, from 1, an output, a version and what is said of its contents",
        "index");
  }
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A style is asked of an element, and this node is not one", "node");
  }
  char selector[48];
  const int length = snprintf(selector, sizeof selector, "::nth-fragment(%" PRIu64 ")", index);
  const void * handle = gmark_css_markup_handle(n);
  uint64_t v = 0;
  GMARK_CSS_Computed_Style * s = NULL;
  GMARK_CSS_Status st = gmark_cssom_document_index(a->document, &rules);
  if (st == GMARK_CSS_OK) {
    st = gmark_cssom_document_computed_style_version(a->document, handle, selector, (size_t)length, &v);
  }
  if (st == GMARK_CSS_OK) {
    st = gmark_cssom_document_computed_style(a->document, handle, selector, (size_t)length, &s);
  }
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  if (!s || !v) {
    gmark_css_computed_free(s);
    return fail(error, GLAY_ERR_INVALID, "markup says the element is not rendered (its element_state), so it is not laid out", "element_state");
  }
  *out = drawn(s);
  *version = v;
  *inside = !gmark_css_rule_index_fragments_alike(rules, index, 0);
  return GLAY_OK;
}

static GLAY_Result cb_style_in_fragments(void * user, GLAY_Node element, GLAY_Pseudo pseudo, uint64_t index, const GLAY_InFragment * places,
    size_t count, const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY || pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER) {
    return cb_style_with_parents(user, element, pseudo, parent, first_line_parent, out, version, error); // (no rule of the document is for it)
  }
  if (!out || !version || (count && !places) || (index && pseudo != GLAY_PSEUDO_NONE)) {
    return fail(error, GLAY_ERR_INVALID, "A style in fragment boxes needs them, an output and a version, and a fragment box is no pseudo-element's here", "index");
  }
  if ((int)pseudo < (int)GLAY_PSEUDO_NONE || (int)pseudo > (int)GLAY_PSEUDO_LAST) {
    return fail(error, GLAY_ERR_INVALID, "A pseudo-element kind is outside the enumeration", "pseudo");
  }
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A style is asked of an element, and this node is not one", "node");
  }
  *out = NULL;
  *version = 0;
  if (never_styled(pseudo) || (pseudo == GLAY_PSEUDO_BACKDROP && !in_top_layer(a, n)) || (details_content(pseudo) && !html_details(n))) {
    return GLAY_OK; // as cb_style_with_parents
  }
  GMARK_CSS_Fragment_Place few[4], * in = few;
  if (count > sizeof few / sizeof few[0] &&
      (count > SIZE_MAX / sizeof *in || !(in = (GMARK_CSS_Fragment_Place *)a->allocator->malloc_fn(a->allocator->ctx, count * sizeof *in)))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory naming the fragment boxes of a style", NULL);
  }
  for (size_t i = 0; i < count; i++) {
    in[i].element = gmark_css_markup_handle((const GMARK_Tree_Node *)places[i].element);
    in[i].index = places[i].index;
  }
  char box[48];
  size_t length = 0;
  const char * selector = glay__pseudo_selector(pseudo, &length);
  if (index) {
    length = (size_t)snprintf(box, sizeof box, "::nth-fragment(%" PRIu64 ")", index);
    selector = box;
  }
  GMARK_CSS_Computed_Style * s = NULL;
  uint64_t v = 0;
  GMARK_CSS_Status st = gmark_cssom_document_computed_style_document_version(a->document, &v);
  if (st == GMARK_CSS_OK) {
    st = gmark_cssom_document_computed_style_in_fragments(a->document, gmark_css_markup_handle(n), selector, length, in, count, parent,
        first_line_parent, &s);
  }
  if (in != few) {
    a->allocator->free_fn(a->allocator->ctx, in);
  }
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  if (!s && pseudo == GLAY_PSEUDO_NONE) {
    return fail(error, GLAY_ERR_INVALID, "markup says the element is not rendered (its element_state), so it is not laid out", "element_state");
  }
  *out = drawn(s);
  *version = v;
  return GLAY_OK;
}

static GLAY_Result cb_fragments_alike(void * user, uint64_t a_index, uint64_t b_index, bool * alike, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_CSS_Rule_Index * rules = NULL;
  GMARK_CSS_Status st = gmark_cssom_document_index(a->document, &rules);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  *alike = gmark_css_rule_index_fragments_alike(rules, a_index, b_index);
  return GLAY_OK;
}

// An anonymous box's style: computed from no declarations in the context the document's own styles are computed in, the
// only one a style of the document can be the parent in. (The quirks mode decides only the font-size keywords.)
static GLAY_Result cb_anonymous_style(void * user, const GMARK_CSS_Computed_Style * parent, GMARK_CSS_Computed_Style ** out,
    GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!parent || !out) {
    return fail(error, GLAY_ERR_INVALID, "An anonymous box's style needs a parent's and an output", NULL);
  }
  GMARK_CSS_Container_Interface ci;
  memset(&ci, 0, sizeof ci);
  ci.size = sizeof ci;
  GMARK_CSS_Status st = gmark_cssom_document_container_interface(a->document, &ci);
  GMARK_CSS_Computed_Style * s = NULL;
  if (st == GMARK_CSS_OK) {
    st = gmark_css_compute_style(ci.compute_context, NULL, parent, NULL, false, &s, NULL);
  }
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  *out = drawn(s);
  return GLAY_OK;
}

// The value of a MathML element's attribute in no namespace, NULL when it has none.
static const char * math_value(const GMARK_Tree_Node * n, const char * name, size_t * length) {
  GMARK_Tree_Attribute at;
  if (!gmark_tree_element_get_attribute(n, NULL, name, &at)) {
    return NULL;
  }
  *length = at.value ? at.value_length : 0;
  return at.value ? at.value : "";
}

static GLAY_Result cb_math_attribute(void * user, GLAY_Node element, const char * name, const char ** value, size_t * length,
    GLAY_Error * error) {
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  (void)user;
  if (!name || !value || !length || gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "An attribute is asked of an element, by its name and with its outputs", "node");
  }
  *length = 0;
  *value = math_value(n, name, length);
  return GLAY_OK;
}

// The value is declared for `offset-distance` in the style of a child of `style`, which has the same font: the property's
// grammar is `<length-percentage>` and no more, and nothing else reads it there. The document answers a container-relative
// unit from the containers of `n`, and reports the read of them as it does a style's.
//
// A math function is not a length here, though the grammar has it: both pinned browsers and web-platform-tests
// (frac-linethickness-002, "Calc() expressions are invalid in MathML Core") take the attribute as invalid.
static GLAY_Result cb_math_length(void * user, GLAY_Node element, const char * name, const GMARK_CSS_Computed_Style * style,
    const GLAY_Unit * basis, GLAY_LengthKind * kind, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  static const char property[] = "offset-distance";
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (!name || !style || !kind || !out || gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A length is asked of an element's attribute, by its name, with a style and its outputs", "node");
  }
  *kind = GLAY_LENGTH_NOT_LENGTH;
  size_t length = 0;
  const char * text = math_value(n, name, &length);
  if (!text) {
    return GLAY_OK;
  }
  GMARK_CSS_Container_Interface ci;
  memset(&ci, 0, sizeof ci);
  ci.size = sizeof ci;
  GMARK_CSS_Status st = gmark_cssom_document_container_interface(a->document, &ci);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  const GMARK_CSS_Registry * registry = gmark_css_compute_context_registry(ci.compute_context);
  GMARK_CSS_Property_Value value;
  st = gmark_css_parse_property_text(registry, property, sizeof property - 1, text, length, NULL, &value);
  if (st != GMARK_CSS_OK) {
    // A value past the limits of a match is not known to be valid, as in a style sheet.
    return st == GMARK_CSS_E_OOM ? markup_failed(a, st, error) : GLAY_OK;
  }
  const GMARK_CSS_Value * root = value.outcome == GMARK_CSS_PROP_RESULT_VALID ? gmark_css_value_set_root(value.set) : NULL;
  if (!root || root->kind == GMARK_CSS_VAL_FUNCTION || root->kind == GMARK_CSS_VAL_PENDING) {
    gmark_css_property_value_free(&value);
    return GLAY_OK;
  }
  GMARK_CSS_Declaration_Block * block = NULL;
  GMARK_CSS_Computed_Style * s = NULL;
  if ((st = gmark_css_block_new(registry, NULL, &block)) == GMARK_CSS_OK &&
      (st = gmark_css_block_add(block, &value, false, NULL)) == GMARK_CSS_OK) {
    st = gmark_cssom_document_block_style(a->document, n, block, style, &s);
  }
  gmark_css_block_free(block);
  gmark_css_property_value_free(&value);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, gmark_css_registry_find_property(registry, property, sizeof property - 1));
  GLAY_Result r = v ? glay_length_resolve(v, basis, glay__used_zoom(s), out, kind, clamped, error)
                    : fail(error, GLAY_ERR_INTERNAL, "markup gave a computed style no offset-distance", name);
  gmark_css_computed_free(s);
  return r;
}

static GLAY_Result cb_text(void * user, GLAY_Node text, const char ** utf8, size_t * length, uint64_t * version,
    GLAY_Error * error) {
  (void)user;
  if (!utf8 || !length || !version) {
    return fail(error, GLAY_ERR_INVALID, "A text read needs its outputs", NULL);
  }
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)text;
  switch (gmark_tree_node_kind(n)) {
  case GMARK_TREE_KIND_TEXT:
  case GMARK_TREE_KIND_CDATA: {
    size_t len = 0;
    const char * d = gmark_tree_node_data(n, &len);
    if (!d) {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave a text node no data", "node");
    }
    *utf8 = d;
    *length = len;
    // markup's per-node stamp: it moves when this node's data is set and on no other change.
    *version = gmark_tree_node_data_generation(n);
    return GLAY_OK;
  }
  case GMARK_TREE_KIND_ENTITY_REFERENCE:
    return fail(error, GLAY_ERR_UNSUPPORTED, "An unresolved XML entity reference has no text in the tree to lay out", "entity-reference");
  default:
    return fail(error, GLAY_ERR_INVALID, "Text is asked of a text node, and this node is not one", "node");
  }
}

static GLAY_Result cb_replaced(void * user, GLAY_Node element, bool * is_replaced, GLAY_Replaced * out, GLAY_Error * error) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "Replaced content is asked of an element, and this node is not one", "node");
  }
  return a->replaced(a->replaced_user, n, is_replaced, out, error);
}

static GLAY_Result cb_image(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image, bool * valid,
    GLAY_Replaced * out, GLAY_Error * error) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "An image is asked of an element, and this node is not one", "node");
  }
  return a->image(a->image_user, n, pseudo, image, valid, out, error);
}

static GLAY_Result cb_image_alpha(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image,
    uint32_t width, uint32_t height, const uint8_t ** alpha, size_t * stride, bool * valid, GLAY_Error * error) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "An image is asked of an element, and this node is not one", "node");
  }
  return a->image_alpha(a->image_alpha_user, n, pseudo, image, width, height, alpha, stride, valid, error);
}

/* An HTML element's local name, or NULL. */
static const char * html_local(const GMARK_Tree_Node * n) {
  const char * ns = gmark_tree_element_namespace(n);
  if (!ns || strcmp(ns, GMARK_TREE_NS_HTML) != 0) {
    return NULL;
  }
  return gmark_tree_element_local_name(n);
}

/* Whether an attribute's value is `word`, ASCII case-insensitively (the HTML Standard's enumerated attributes). */
static bool attribute_is(const GMARK_Tree_Node * n, const char * name, const char * word) {
  GMARK_Tree_Attribute at;
  size_t len = strlen(word);
  if (!gmark_tree_element_get_attribute(n, NULL, name, &at) || !at.value || at.value_length != len) {
    return false;
  }
  for (size_t i = 0; i < len; i++) {
    char c = at.value[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c != word[i]) {
      return false;
    }
  }
  return true;
}

/* A span: the rules for parsing non-negative integers, an absent attribute and an error being 1, held to `most`. */
static uint32_t span_of(const GMARK_Tree_Node * n, const char * name, int32_t most) {
  GMARK_Tree_Attribute at;
  int32_t v;
  if (!gmark_tree_element_get_attribute(n, NULL, name, &at) || !at.value ||
      !gmark_css_html_parse_non_negative_integer(at.value, at.value_length, &v)) {
    return 1;
  }
  return (uint32_t)(v < most ? v : most);
}

/* HTML, "Forming a table", and MathML Core, "Entry in Table or Matrix": a `columnspan` "has the same syntax and semantics
   as the colspan attribute" of a `td`. Of these only a `rowspan` may be 0, every row to the end of the group. */
static GLAY_Result cb_cell_spans(void * user, GLAY_Node element, uint32_t * columns, uint32_t * rows, GLAY_Error * error) {
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  const char * column_attribute = NULL;
  (void)user;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "Spans are asked of an element, and this node is not one", "node");
  }
  *columns = *rows = 1;
  const char * name = html_local(n);
  if (name) {
    if (!strcmp(name, "td") || !strcmp(name, "th")) {
      column_attribute = "colspan";
      *rows = span_of(n, "rowspan", 65534);
    }
    else if (!strcmp(name, "col") || !strcmp(name, "colgroup")) {
      column_attribute = "span";
    }
  }
  else {
    const char * ns = gmark_tree_element_namespace(n);
    if (ns && !strcmp(ns, GMARK_TREE_NS_MATHML) && !strcmp(gmark_tree_element_local_name(n), "mtd")) {
      column_attribute = "columnspan";
      *rows = span_of(n, "rowspan", 65534);
    }
  }
  if (column_attribute) {
    *columns = span_of(n, column_attribute, 1000);
    *columns = *columns ? *columns : 1;
  }
  return GLAY_OK;
}

/* A frameset's `border` in px, of which the Standard says nothing: the integer it begins with; 0 for one that is no number, as in
   both pinned browsers; and 1 for a negative one, as in Chromium (Firefox has 0). */
static int32_t frameset_border(const GMARK_Tree_Attribute * at) {
  int32_t width = 0;
  if (!at->value || !gmark_css_html_parse_integer(at->value, at->value_length, &width)) {
    return 0;
  }
  return width < 0 ? 1 : width;
}

/* Whether a `frameborder` gives a frame or frameset a border: 1, 0, or -1 for one that says nothing.

   The text has a border where the first character is "1", "y" or "Y", and none for any other value. For a frameset both pinned
   browsers know the values 0, 1, no and yes, and take any other for none at all, which is done here. For a frame Firefox does the same,
   and Chromium has a border for a number other than 0: where they agree (`2`) against the text there is one, else the text is kept. */
static int frame_bordered(const GMARK_Tree_Attribute * at, bool frameset) {
  const char * v = at->value ? at->value : "";
  const size_t n = at->value ? at->value_length : 0;
  int32_t number = 0;
  if (!frameset) {
    return n && (v[0] == 'y' || v[0] == 'Y' || (gmark_css_html_parse_integer(v, n, &number) && number));
  }
  if (n == 1 && (v[0] == '0' || v[0] == '1')) {
    return v[0] == '1';
  }
  if (n == 2 && (v[0] | 0x20) == 'n' && (v[1] | 0x20) == 'o') {
    return 0;
  }
  return n == 3 && (v[0] | 0x20) == 'y' && (v[1] | 0x20) == 'e' && (v[2] | 0x20) == 's' ? 1 : -1;
}

/* "Frames and framesets": whether a frame or frameset has a border, and its color, each from the nearest of it and the
   framesets around it whose attribute says (an unreadable color says nothing); and a frameset's own attributes. */
static void frame_attributes(const GMARK_Tree_Node * n, bool frameset, GLAY_HtmlRendering * out) {
  GMARK_Tree_Attribute at;
  bool bordered = false, colored = false;
  if (frameset) {
    if (gmark_tree_element_get_attribute(n, NULL, "cols", &at)) {
      out->frameset_columns = at.value;
      out->frameset_columns_length = at.value_length;
    }
    if (gmark_tree_element_get_attribute(n, NULL, "rows", &at)) {
      out->frameset_rows = at.value;
      out->frameset_rows_length = at.value_length;
    }
    if (gmark_tree_element_get_attribute(n, NULL, "border", &at)) {
      out->frameset_border_width = frameset_border(&at);
    }
  }
  out->frame_border = true;
  memset(out->frame_border_color, 0x80, sizeof out->frame_border_color); // gray
  while (n && !(bordered && colored)) {
    if (!bordered && gmark_tree_element_get_attribute(n, NULL, "frameborder", &at)) {
      const int says = frame_bordered(&at, frameset);
      out->frame_border = says != 0;
      bordered = says >= 0;
    }
    if (!colored && gmark_tree_element_get_attribute(n, NULL, "bordercolor", &at) && at.value) {
      colored = gmark_css_html_parse_legacy_color(at.value, at.value_length, out->frame_border_color);
    }
    n = gmark_tree_node_parent(n);
    const char * name = n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? html_local(n) : NULL;
    if (!name || strcmp(name, "frameset") != 0) {
      break;
    }
    frameset = true;
  }
}

/* The HTML Standard's rendering rules that markup reports and no computed value carries: the alignment of an `align`
   attribute or a `center` element (gmark_css_html_alignment(), asked only of an element that has one, through an
   element interface made for the call so that nothing it caches outlives a change of the tree), and a vertical
   `marquee` (Rendering, "The marquee element": `direction` is an enumerated attribute whose up and down states are
   its two keywords). Then the state of an `input`, as far as its `display` goes, and the caller's part. */
static GLAY_Result cb_html_rendering(void * user, GLAY_Node element, GLAY_HtmlRendering * out, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  const char * name;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "HTML rendering is asked of an element, and this node is not one", "node");
  }
  name = html_local(n);
  if (name && (strcmp(name, "center") == 0 || gmark_tree_element_get_attribute(n, NULL, "align", NULL))) {
    GMARK_CSS_Markup_Adapter * css = NULL;
    GMARK_CSS_HTML_Alignment al;
    GMARK_CSS_Status st = gmark_css_markup_adapter_new(gmark_tree_node_document(n), NULL, &css);
    if (st == GMARK_CSS_OK) {
      memset(&al, 0, sizeof al);
      st = gmark_css_html_alignment(gmark_css_markup_interface(css), gmark_css_markup_handle(n), &al);
      gmark_css_markup_adapter_free(css);
    }
    if (st != GMARK_CSS_OK) {
      a->last_status = st;
      return fail(error, glay_result_from_markup_status(st), "markup could not report an element's HTML alignment", "html_rendering");
    }
    out->applicable_align = al.applicable_align;
    out->middle_on_baseline = al.middle_on_baseline;
    switch (al.descendants) {
    case GMARK_CSS_HTML_ALIGN_LEFT: out->align_descendants = GLAY_HTML_ALIGN_LEFT; break;
    case GMARK_CSS_HTML_ALIGN_CENTER: out->align_descendants = GLAY_HTML_ALIGN_CENTER; break;
    case GMARK_CSS_HTML_ALIGN_RIGHT: out->align_descendants = GLAY_HTML_ALIGN_RIGHT; break;
    default: out->align_descendants = GLAY_HTML_ALIGN_NONE; break;
    }
  }
  if (name && strcmp(name, "marquee") == 0) {
    out->vertical_marquee = attribute_is(n, "direction", "up") || attribute_is(n, "direction", "down");
  }
  if (name && strcmp(name, "input") == 0) {
    out->input = attribute_is(n, "type", "checkbox") || attribute_is(n, "type", "radio") ? GLAY_HTML_INPUT_CHECKABLE
        : attribute_is(n, "type", "image")                                                ? GLAY_HTML_INPUT_IMAGE_BUTTON
                                                                                          : GLAY_HTML_INPUT_OTHER;
    static const char * const buttons[] = {"button", "submit", "reset", "date", "time", "datetime-local", "month", "week"};
    for (size_t i = 0; i < sizeof buttons / sizeof *buttons; i++) {
      if (attribute_is(n, "type", buttons[i])) {
        out->input_sizing = GLAY_HTML_INPUT_SIZING_BUTTON;
      }
    }
    if (attribute_is(n, "type", "range")) {
      out->input_sizing = GLAY_HTML_INPUT_SIZING_RANGE;
    }
  }
  out->nowrap = name && gmark_tree_element_get_attribute(n, NULL, "nowrap", NULL);
  out->frameset_border_width = -1;
  if (name && (strcmp(name, "frameset") == 0 || strcmp(name, "frame") == 0)) {
    frame_attributes(n, name[5] != 0, out);
  }
  if (a->html_rendering) {
    return a->html_rendering(a->html_rendering_user, n, out, error);
  }
  return GLAY_OK;
}

static const char * cb_html_name(void * user, GLAY_Node element) {
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  (void)user;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return NULL;
  }
  const char * ns = gmark_tree_element_namespace(n);
  if (!ns || strcmp(ns, GMARK_TREE_NS_HTML) != 0) {
    return NULL;
  }
  return gmark_tree_element_local_name(n);
}

static const char * cb_element_name(void * user, GLAY_Node element, const char ** namespace_uri) {
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  (void)user;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return NULL;
  }
  *namespace_uri = gmark_tree_element_namespace(n);
  return gmark_tree_element_local_name(n);
}

/* Free the path data the last url_shape() gave. */
static void shape_release(GLAY_MarkupTree * a) {
  if (a->shape_path) {
    gmark_cssom_buffer_free(gmark_cssom_document_allocator(a->document), a->shape_path);
    a->shape_path = NULL;
  }
}

static GLAY_Result cb_counter_style(void * user, const char * name, size_t length, uint32_t context,
    const GMARK_CSS_Counter_Style ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_CSS_Counter_Style * s = NULL;
  uint64_t v = 0;
  GMARK_CSS_Status st = gmark_cssom_document_counter_style(a->document, name, length, context, &s, &v);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  *out = s;
  *version = v;
  return GLAY_OK;
}

/* The at-keyword of a margin box in an @page rule, without its `@`; NULL for the page context and what markup has no rule for. */
static const char * margin_name(GLAY_Pseudo area) {
  switch (area) {
  case GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER: return "top-left-corner";
  case GLAY_PSEUDO_PAGE_TOP_LEFT: return "top-left";
  case GLAY_PSEUDO_PAGE_TOP_CENTER: return "top-center";
  case GLAY_PSEUDO_PAGE_TOP_RIGHT: return "top-right";
  case GLAY_PSEUDO_PAGE_TOP_RIGHT_CORNER: return "top-right-corner";
  case GLAY_PSEUDO_PAGE_RIGHT_TOP: return "right-top";
  case GLAY_PSEUDO_PAGE_RIGHT_MIDDLE: return "right-middle";
  case GLAY_PSEUDO_PAGE_RIGHT_BOTTOM: return "right-bottom";
  case GLAY_PSEUDO_PAGE_BOTTOM_RIGHT_CORNER: return "bottom-right-corner";
  case GLAY_PSEUDO_PAGE_BOTTOM_RIGHT: return "bottom-right";
  case GLAY_PSEUDO_PAGE_BOTTOM_CENTER: return "bottom-center";
  case GLAY_PSEUDO_PAGE_BOTTOM_LEFT: return "bottom-left";
  case GLAY_PSEUDO_PAGE_BOTTOM_LEFT_CORNER: return "bottom-left-corner";
  case GLAY_PSEUDO_PAGE_LEFT_BOTTOM: return "left-bottom";
  case GLAY_PSEUDO_PAGE_LEFT_MIDDLE: return "left-middle";
  case GLAY_PSEUDO_PAGE_LEFT_TOP: return "left-top";
  case GLAY_PSEUDO_PAGE_FOOTNOTES: return "footnote";
  default: return NULL;
  }
}

/* "User agents must behave as though the values in the following table were established by rules in the UA default style sheet" (CSS Paged
   Media 3, table 2). And of the footnote area "user agents may set a default max-height value" (CSS Generated Content for Paged Media 3, 2.5):
   some of the text is on every page. */
static const char * margin_defaults(const char * margin) {
  static const struct {
    const char * name, * css;
  } table[] = {
      {"top-left-corner", "text-align:right;vertical-align:middle"},
      {"top-left", "text-align:left;vertical-align:middle"},
      {"top-center", "text-align:center;vertical-align:middle"},
      {"top-right", "text-align:right;vertical-align:middle"},
      {"top-right-corner", "text-align:left;vertical-align:middle"},
      {"left-top", "text-align:center;vertical-align:top"},
      {"left-middle", "text-align:center;vertical-align:middle"},
      {"left-bottom", "text-align:center;vertical-align:bottom"},
      {"right-top", "text-align:center;vertical-align:top"},
      {"right-middle", "text-align:center;vertical-align:middle"},
      {"right-bottom", "text-align:center;vertical-align:bottom"},
      {"bottom-left-corner", "text-align:right;vertical-align:middle"},
      {"bottom-left", "text-align:left;vertical-align:middle"},
      {"bottom-center", "text-align:center;vertical-align:middle"},
      {"bottom-right", "text-align:right;vertical-align:middle"},
      {"bottom-right-corner", "text-align:left;vertical-align:middle"},
      {"footnote", "max-height:80%"},
  };
  for (size_t i = 0; i < sizeof table / sizeof *table; i++) {
    if (strcmp(table[i].name, margin) == 0) {
      return table[i].css;
    }
  }
  return NULL;
}

/* Whether `rule` is that of the margin box `margin`. */
static bool margin_is(const GMARK_CSS_Atrule * rule, const char * margin) {
  size_t n;
  const char * name = gmark_css_atrule_kind(rule) == GMARK_CSS_ATRULE_PAGE_MARGIN ? gmark_css_atrule_name(rule, &n) : NULL;
  return name && n == strlen(margin) && memcmp(name, margin, n) == 0;
}

/* The declarations of properties in `rule` as text, to `out` or only counted where that is NULL; the length. */
static size_t declarations_of(const GMARK_CSS_Atrule * rule, char * out) {
  GMARK_CSS_Atrule_Descriptor d;
  size_t n = 0;
  for (size_t i = 0; gmark_css_atrule_descriptor_at(rule, i, &d); i++) {
    const struct {
      const char * text;
      size_t length;
    } parts[] = {{d.name, d.name_length}, {":", 1}, {d.exact_text.data, d.exact_text.length}, {"!important", d.important ? 10u : 0u}, {";", 1}};
    for (size_t k = 0; d.property && k < sizeof parts / sizeof *parts; k++) {
      if (out && parts[k].length) {
        memcpy(out + n, parts[k].text, parts[k].length);
      }
      n += parts[k].length;
    }
  }
  return n;
}

/* The rules of the pages of the document (its own tree scope's: "@page rules are the document's"). */
static GLAY_Result page_rules(GLAY_MarkupTree * a, const GMARK_CSS_Atrule_Set ** set, uint64_t * version, GLAY_Error * error) {
  GMARK_CSS_Status st = gmark_cssom_document_resource_rules(a->document, 0, set, version);
  return st == GMARK_CSS_OK ? GLAY_OK : markup_failed(a, st, error);
}

/* Each block of declarations of the page context `page`, or of its margin box `margin`, is one entry of the cascade, with the origin, the
   layer and the specificity of its rule: "Declarations in page and margin contexts cascade just like declarations in style rule for
   elements" (CSS Paged Media 3, 4.4). `*found`: whether there is one. */
static GLAY_Result page_compute(GLAY_MarkupTree * a, const GMARK_CSS_Atrule_Set * set, const GMARK_CSS_Page_Match * rules, size_t count,
    const char * margin, const GMARK_CSS_Computed_Style * parent, GMARK_CSS_Computed_Style ** out, bool * found, GLAY_Error * error) {
  const GLAY_Allocator * al = a->allocator;
  const char * defaults = margin ? margin_defaults(margin) : NULL;
  const bool always = margin && strcmp(margin, "footnote") == 0; /* (notes need no rule to be shown) */
  GMARK_CSS_Style_Entry * entries = NULL;
  char * text = NULL;
  size_t blocks = 0, bytes = 0;
  GMARK_CSS_Status st = GMARK_CSS_OK;
  *found = false;
  for (int fill = 0; fill < 2; fill++) {
    size_t at = 0;
    blocks = 0;
    for (size_t i = 0; i < count; i++) {
      const GMARK_CSS_Atrule * rule = rules[i].rule;
      const size_t n = margin ? gmark_css_atrule_child_count(rule) : 1;
      for (size_t k = 0; k < n; k++) {
        const GMARK_CSS_Atrule * block = margin ? gmark_css_atrule_child_at(rule, k) : rule;
        size_t length;
        if (margin && !margin_is(block, margin)) {
          continue;
        }
        length = declarations_of(block, fill ? text + at : NULL);
        if (fill) {
          GMARK_CSS_Style_Entry * e = &entries[blocks];
          e->keys.origin = rules[i].origin;
          e->keys.layer = rules[i].layer;
          e->keys.specificity = gmark_css_specificity_make(rules[i].specificity.f, rules[i].specificity.g, rules[i].specificity.h);
          e->keys.rule = (uint32_t)blocks + 1; /* (they are in order within an origin, layer and specificity) */
          e->text.data = text + at;
          e->text.length = length;
        }
        blocks++;
        at += length;
      }
    }
    if ((!blocks && !always) || fill) {
      break;
    }
    bytes = at;
    entries = blocks >= SIZE_MAX / sizeof *entries ? NULL : (GMARK_CSS_Style_Entry *)al->calloc_fn(al->ctx, blocks + 1, sizeof *entries);
    text = (char *)al->malloc_fn(al->ctx, bytes + 1);
    if (!entries || !text) {
      al->free_fn(al->ctx, entries);
      al->free_fn(al->ctx, text);
      return fail(error, GLAY_ERR_OOM, "Out of memory gathering the declarations of a page", NULL);
    }
  }
  if (blocks || !margin || always) {
    GMARK_CSS_Style_Options options;
    memset(&options, 0, sizeof options); /* the entries alone: a page has no attributes, and no selector matches it */
    if (defaults) {
      GMARK_CSS_Style_Entry * e = &entries[blocks++]; /* (its rule is 0, the first: a user-agent rule of the document's overrides it) */
      e->keys.origin = GMARK_CSS_ORIGIN_USER_AGENT;
      e->text.data = defaults;
      e->text.length = strlen(defaults);
    }
    options.layers = set ? gmark_css_atrule_set_layers(set) : NULL;
    st = gmark_css_style_compute(a->page_context, NULL, parent, entries, blocks, &options, out, NULL);
    *found = true;
  }
  al->free_fn(al->ctx, entries);
  al->free_fn(al->ctx, text);
  return st == GMARK_CSS_OK ? GLAY_OK : markup_failed(a, st, error);
}

static GMARK_CSS_Size size_of(const GLAY_Unit size[2]) {
  return (GMARK_CSS_Size){glay_unit_to_px(size[0]), glay_unit_to_px(size[1])};
}

static GLAY_Result cb_viewport(void * user, const double * size, uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_CSS_Size px = size ? (GMARK_CSS_Size){size[0], size[1]} : (GMARK_CSS_Size){0, 0};
  uint64_t before = 0, after = 0;
  GMARK_CSS_Status st;
  /* (the document's own version, since another adapter over it may have set another) */
  if ((st = gmark_cssom_document_computed_style_document_version(a->document, &before)) == GMARK_CSS_OK &&
      (st = gmark_cssom_document_set_viewport(a->document, size ? &px : NULL)) == GMARK_CSS_OK) {
    st = gmark_cssom_document_computed_style_document_version(a->document, &after);
  }
  a->viewports += st == GMARK_CSS_OK && before != after;
  *version = a->viewports;
  if (st == GMARK_CSS_E_UNSUPPORTED) {
    return fail(error, GLAY_ERR_UNSUPPORTED,
        "The document computes in a context of the caller's, whose viewport is not the page area of the first page", "viewport");
  }
  return st == GMARK_CSS_OK ? GLAY_OK : markup_failed(a, st, error);
}

/* What a page context inherits from, and the context to compute the page rules in: the root element's style, or the initial values in a
   document with no root. */
static GLAY_Result page_parent(GLAY_MarkupTree * a, const GLAY_Unit size[2], GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  const GMARK_Tree_Node * root = (const GMARK_Tree_Node *)a->table.root(a);
  const GMARK_CSS_Size px = size_of(size);
  GMARK_CSS_Status st = GMARK_CSS_OK;
  a->page_context = NULL;
  if (root) {
    st = gmark_cssom_document_root_style_at_viewport(a->document, gmark_css_markup_handle(root), &px, out, &a->page_context);
  }
  if (st == GMARK_CSS_E_UNSUPPORTED) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "The document computes in a context of the caller's, whose viewport is not the size of a page",
        "page_style");
  }
  if (st == GMARK_CSS_OK && !a->page_context) {
    GMARK_CSS_Container_Interface ci;
    memset(&ci, 0, sizeof ci);
    ci.size = sizeof ci;
    st = gmark_cssom_document_container_interface(a->document, &ci);
    a->page_context = ci.compute_context;
  }
  return st == GMARK_CSS_OK ? GLAY_OK : markup_failed(a, st, error);
}

static GLAY_Result cb_page_style(void * user, const GMARK_CSS_Page_Context * page, GLAY_Pseudo area, const GLAY_Unit size[2],
    const GMARK_CSS_Computed_Style * parent, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const char * margin = margin_name(area);
  const GMARK_CSS_Atrule_Set * set = NULL;
  GMARK_CSS_Page_Match * rules = NULL;
  GMARK_CSS_Computed_Style * root = NULL;
  size_t count;
  bool found;
  GLAY_Result r;
  *out = NULL;
  if ((r = page_rules(a, &set, version, error)) != GLAY_OK || (area != GLAY_PSEUDO_PAGE && !margin)) {
    return r;
  }
  count = set ? gmark_css_atrule_set_page_collect(set, page, NULL, 0) : 0;
  if (count) {
    rules = count > SIZE_MAX / sizeof *rules ? NULL : (GMARK_CSS_Page_Match *)a->allocator->malloc_fn(a->allocator->ctx, count * sizeof *rules);
    if (!rules) {
      return fail(error, GLAY_ERR_OOM, "Out of memory finding the rules of a page", NULL);
    }
    gmark_css_atrule_set_page_collect(set, page, rules, count);
  }
  if (margin || (r = page_parent(a, size, &root, error)) == GLAY_OK) {
    r = page_compute(a, set, rules, count, margin, margin ? parent : root, out, &found, error);
  }
  gmark_css_computed_free(root);
  a->allocator->free_fn(a->allocator->ctx, rules);
  return r;
}

/* The one or two lengths of `text`, computed for a box that inherits from `style`: as those of `property`, whose grammar has the same. */
static GLAY_Result page_lengths(GLAY_MarkupTree * a, const GMARK_CSS_Atrule_Descriptor * d, const GMARK_CSS_Computed_Style * style,
    const char * property, double lengths[2], GLAY_Error * error) {
  const GLAY_Allocator * al = a->allocator;
  const size_t name = strlen(property), length = name + 1 + d->exact_text.length;
  char * text = (char *)al->malloc_fn(al->ctx, length);
  GMARK_CSS_Computed_Style * s = NULL;
  GMARK_CSS_Style_Entry entry;
  GMARK_CSS_Style_Options options;
  GMARK_CSS_Status st;
  GLAY_Result r = GLAY_OK;
  if (!text) {
    return fail(error, GLAY_ERR_OOM, "Out of memory computing the size of a page", NULL);
  }
  memcpy(text, property, name);
  text[name] = ':';
  memcpy(text + name + 1, d->exact_text.data, d->exact_text.length);
  memset(&entry, 0, sizeof entry);
  memset(&options, 0, sizeof options);
  entry.keys.origin = GMARK_CSS_ORIGIN_AUTHOR;
  entry.text.data = text;
  entry.text.length = length;
  st = gmark_css_style_compute(a->page_context, NULL, style, &entry, 1, &options, &s, NULL);
  al->free_fn(al->ctx, text);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, gmark_css_registry_find_property(
      gmark_css_compute_context_registry(a->page_context), property, name));
  for (size_t i = 0; r == GLAY_OK && i < 2; i++) {
    const GMARK_CSS_Value * one = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count ? &v->children[i < v->child_count ? i : 0] : v;
    if (one && (one->kind == GMARK_CSS_VAL_DIMENSION || one->kind == GMARK_CSS_VAL_ZERO)) {
      lengths[i] = one->kind == GMARK_CSS_VAL_ZERO ? 0 : glay__in_css_px(one->number * glay__used_zoom(s), s);
    }
    else {
      r = fail(error, GLAY_ERR_INTERNAL, "markup computed the size of a page to no length", "size");
    }
  }
  gmark_css_computed_free(s);
  return r;
}

static bool is_length(const GMARK_CSS_Value * v) {
  return v->math || v->kind == GMARK_CSS_VAL_ZERO || v->kind == GMARK_CSS_VAL_DIMENSION;
}

static GLAY_Result cb_page_descriptor(void * user, const GMARK_CSS_Page_Context * page, GLAY_Pseudo area, const GMARK_CSS_Computed_Style * style,
    const char * name, GMARK_CSS_Atrule_Descriptor * out, double lengths[2], bool * found, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_CSS_Atrule_Set * set = NULL;
  const char * margin = area == GLAY_PSEUDO_PAGE ? NULL : margin_name(area);
  const GMARK_CSS_Value * v;
  GLAY_Result r = page_rules(a, &set, NULL, error);
  *found = r == GLAY_OK && set && gmark_css_atrule_set_page_descriptor(set, page, margin, margin ? strlen(margin) : 0, name, strlen(name), out);
  v = *found && out->set ? gmark_css_value_set_root(out->set) : NULL;
  if (v && (is_length(v) || (v->kind == GMARK_CSS_VAL_LIST && v->child_count && is_length(&v->children[0])))) {
    r = page_lengths(a, out, style, strcmp(name, "bleed") == 0 ? "margin-top" : "border-spacing", lengths, error); /* (a bleed may be negative) */
  }
  return r;
}

/* A family's @font-feature-values: the document's resource rules for the tree scope of `context`, the family looked
   up by its folded key in that scope and the ones above it (gmark_css_atrule_set_feature_values_in()). */
static GLAY_Result cb_feature_values(void * user, const char * family, size_t length, uint32_t context,
    const GMARK_CSS_Feature_Values ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_CSS_Atrule_Set * set = NULL;
  uint64_t v = 0;
  GMARK_CSS_Status st = gmark_cssom_document_resource_rules(a->document, context, &set, &v);
  *out = NULL;
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  *version = v;
  if (set && length) {
    /* Full case folding grows a character to at most three. */
    size_t cap = length > (SIZE_MAX - 4) / 3 ? 0 : length * 3 + 4, n;
    char * key = cap ? (char *)a->allocator->malloc_fn(a->allocator->ctx, cap) : NULL;
    if (!key) {
      return fail(error, GLAY_ERR_OOM, "Out of memory folding a font family name", NULL);
    }
    n = gmark_css_atrule_set_family_key(family, length, key, cap);
    *out = n ? gmark_css_atrule_set_feature_values_in(set, key, n, NULL) : NULL;
    a->allocator->free_fn(a->allocator->ctx, key);
  }
  return GLAY_OK;
}

/* A url() of `element`'s style as path data (gmark_cssom_document_svg_shape(), which answers "M 0 0" for a shape with no
   geometry too), kept until the next call. */
static GLAY_Result cb_url_shape(void * user, GLAY_Node element, const char * url, size_t length, double width, double height,
    const char ** path, size_t * path_length, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  GMARK_CSS_SVG_Shape shape;
  GMARK_CSS_Status st;
  memset(&shape, 0, sizeof shape);
  st = gmark_cssom_document_svg_shape(a->document, gmark_css_markup_handle(n), url, length, width, height, &shape);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  shape_release(a);
  a->shape_path = shape.path;
  *path = shape.is_shape && strcmp(shape.path, "M 0 0") != 0 ? shape.path : NULL;
  *path_length = shape.path_length;
  return GLAY_OK;
}

/* The element a link leads to: `url` a url() or a string, of which only a fragment alone names something of the document. */
static GLAY_Result cb_link_target(void * user, GLAY_Node element, const GMARK_CSS_Value * url, GLAY_Node * out, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  GMARK_CSS_SVG_Shape shape;
  GMARK_CSS_Status st;
  if (!url || (url->kind != GMARK_CSS_VAL_URL && url->kind != GMARK_CSS_VAL_STRING)) {
    return GLAY_OK;
  }
  memset(&shape, 0, sizeof shape);
  st = gmark_cssom_document_svg_shape(a->document, gmark_css_markup_handle((const GMARK_Tree_Node *)element), url->text.data, url->text.length, 0, 0, &shape);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  gmark_cssom_buffer_free(gmark_cssom_document_allocator(a->document), shape.path);
  *out = (GLAY_Node)shape.element;
  return GLAY_OK;
}

static GLAY_Result cb_state_style(void * user, GLAY_Node element, GLAY_Pseudo pseudo, uint32_t states,
    GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  size_t length = 0;
  const char * selector = glay__pseudo_selector(pseudo, &length);
  *out = NULL;
  *version = 0;
  if (!selector) {
    return fail(error, GLAY_ERR_INVALID, "Only a pseudo-element's style is asked in a state", "pseudo");
  }
  const GMARK_CSS_Status st = gmark_cssom_document_computed_style_in_state(a->document,
      gmark_css_markup_handle((const GMARK_Tree_Node *)element), selector, length, markup_states(states), out);
  if (st == GMARK_CSS_OK) {
    *out = drawn(*out);
  }
  return st == GMARK_CSS_OK ? GLAY_OK : markup_failed(a, st, error);
}

/* The element an HTML or SVG link scrolls to: one whose href is a fragment alone. */
static GLAY_Node cb_scroll_target(void * user, GLAY_Node element) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  const char * ns = gmark_tree_element_namespace(n), * local = gmark_tree_element_local_name(n);
  GMARK_Tree_Attribute at;
  GMARK_CSS_SVG_Shape shape;
  const bool html = ns && strcmp(ns, GMARK_TREE_NS_HTML) == 0;
  if (!local || !(html ? strcmp(local, "a") == 0 || strcmp(local, "area") == 0
                       : ns && strcmp(ns, GMARK_TREE_NS_SVG) == 0 && strcmp(local, "a") == 0) ||
      !(gmark_tree_element_get_attribute(n, NULL, "href", &at) ||
          (!html && gmark_tree_element_get_attribute(n, GMARK_TREE_NS_XLINK, "href", &at))) ||
      at.value_length < 2 || at.value[0] != '#') {
    return NULL;
  }
  memset(&shape, 0, sizeof shape);
  if (gmark_cssom_document_svg_shape(a->document, gmark_css_markup_handle(n), at.value, at.value_length, 0, 0, &shape) != GMARK_CSS_OK) {
    return NULL;
  }
  gmark_cssom_buffer_free(gmark_cssom_document_allocator(a->document), shape.path);
  return (GLAY_Node)shape.element;
}

/* The metrics nothing measured behind the media queries of the document's rules: its rule index's (made current
   here, as a computed style's read would). */
static GLAY_Result cb_media_assumed(void * user, uint32_t * out, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  const GMARK_CSS_Rule_Index * idx = NULL;
  GMARK_CSS_Status st;
  if (!out) {
    return fail(error, GLAY_ERR_INVALID, "The metrics behind the media queries need somewhere to go", "out");
  }
  *out = 0;
  if ((st = gmark_cssom_document_index(a->document, &idx)) != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  *out = gmark_css_rule_index_media_assumed(idx);
  return GLAY_OK;
}

/* The content language (HTML 3.2.6.2, XML 1.0 2.12) an element declares: its `xml:lang` or, on an HTML element, its `lang`
   attribute, `xml:lang` first where it has both; "" for an empty one, which says the language is unknown. An element with
   neither has its parent's. */
static const char * cb_lang(void * user, GLAY_Node element, size_t * length, GLAY_Node * from) {
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  const GMARK_Tree_Node * parent = gmark_tree_node_parent(n);
  const char * ns = gmark_tree_element_namespace(n);
  GMARK_Tree_Attribute at;
  (void)user;
  if (gmark_tree_element_get_attribute(n, GMARK_TREE_NS_XML, "lang", &at) ||
      (ns && strcmp(ns, GMARK_TREE_NS_HTML) == 0 && gmark_tree_element_get_attribute(n, NULL, "lang", &at))) {
    *length = at.value_length;
    return at.value_length ? at.value : "";
  }
  *length = 0;
  if (parent && gmark_tree_shadow_root_host(parent)) {
    parent = gmark_tree_shadow_root_host(parent); // a shadow tree's language is its host's where nothing inside says
  }
  *from = parent && gmark_tree_node_kind(parent) == GMARK_TREE_KIND_ELEMENT ? parent : NULL;
  return NULL;
}

// ---- container queries ----

// Fail with what markup said of a container-query call, keeping its status, naming the call.
static GLAY_Result container_failed(GLAY_MarkupTree * a, GMARK_CSS_Status status, const char * message, GLAY_Error * error) {
  a->last_status = status;
  GLAY_Result r = glay_result_from_markup_status(status);
  return fail(error, r == GLAY_OK ? GLAY_ERR_INTERNAL : r, message, "markup");
}

// The adapter's container interface: the document's computed styles, layout's boxes.
static const GMARK_CSS_Computed_Style * ci_computed_style(void * user, GMARK_CSS_Element_Handle element, GMARK_CSS_Container_Pseudo pseudo) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  return a->document_ci.computed_style ? a->document_ci.computed_style(a->document_ci.user, element, pseudo) : NULL;
}

static bool ci_content_box(void * user, GMARK_CSS_Element_Handle container, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Container_Metrics * out) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  // A markup element handle is the node (gmark_css_markup_handle()).
  return a->bound && a->source.content_box && a->source.content_box(a->source.user, (GLAY_Node)container, pseudo, out);
}

static bool ci_scroll_state(void * user, GMARK_CSS_Element_Handle container, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Container_Scroll_State * out) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  return a->bound && a->source.scroll_state && a->source.scroll_state(a->source.user, (GLAY_Node)container, pseudo, out);
}

static bool ci_anchored_fallback(void * user, GMARK_CSS_Element_Handle container, GMARK_CSS_Container_Pseudo pseudo, const GMARK_CSS_String * value,
    bool * matches) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  return a->bound && a->source.anchored_fallback &&
         a->source.anchored_fallback(a->source.user, (GLAY_Node)container, pseudo, value, matches);
}

// Make the conditions from the base and the adapter's container interface over the document's current one, and give
// them to the document.
static GLAY_Result install(GLAY_MarkupTree * a, GMARK_CSSOM_Outcome * outcome, GLAY_Error * error) {
  GMARK_CSS_Container_Interface ci;
  memset(&ci, 0, sizeof ci);
  ci.size = sizeof ci;
  GMARK_CSS_Status st = gmark_cssom_document_container_interface(a->document, &ci);
  if (st != GMARK_CSS_OK) {
    return container_failed(a, st, "markup failed to give the document's container interface", error);
  }
  GMARK_CSS_Container_Interface mine = ci;
  mine.user = a;
  mine.computed_style = ci_computed_style;
  mine.content_box = ci_content_box;
  mine.scroll_state = ci_scroll_state;
  mine.anchored_fallback = ci_anchored_fallback;
  /* `box_contains` (CSS Conditional 5, 5.1: a container whose box is not an ancestor box of the querying element's is not
     eligible) stays unset: every box layout generates is inside the boxes of its element's ancestors, an absolutely
     positioned one among them, but for the top layer's, whose element ancestors both pinned browsers keep as its
     containers. */
  mine.box_contains = NULL;
  GMARK_CSS_Conditions_Options o = a->has_base ? a->base : a->document_options;
  o.container = &mine;
  if (!o.element_interface) {
    o.element_interface = a->document_options.element_interface;
  }
  GMARK_CSS_Conditions * made = NULL;
  if ((st = gmark_css_conditions_new(a->registry, &o, &made)) != GMARK_CSS_OK) {
    return container_failed(a, st, "markup failed to make the conditions object", error);
  }
  if ((st = gmark_cssom_document_set_conditions(a->document, made, outcome)) != GMARK_CSS_OK) {
    gmark_css_conditions_free(made);
    return container_failed(a, st, "markup failed to give the document its conditions", error);
  }
  gmark_css_conditions_free(a->installed);
  a->installed = made;
  a->document_ci = ci;
  return GLAY_OK;
}

static GLAY_Result cb_containers(void * user, const GLAY_ContainerSource * source, uint32_t flags, bool * restyled, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!source || !restyled || (flags & ~(GLAY_CONTAINERS_CHANGED | GLAY_CONTAINERS_RESTART | GLAY_CONTAINERS_GONE))) {
    return fail(error, GLAY_ERR_INVALID, "A containers call needs a source, an output and known flags", NULL);
  }
  if (source->size < offsetof(GLAY_ContainerSource, anchored_fallback) + sizeof source->anchored_fallback) {
    return fail(error, GLAY_ERR_INVALID, "The container source's size is below the struct's", "size");
  }
  if (flags & GLAY_CONTAINERS_GONE) {
    if (a->bound && a->source.user == source->user) {
      a->bound = false;
      a->source_gone = true;
      gmark_cssom_document_containers_changed(a->document);
    }
    return GLAY_OK;
  }
  if (gmark_cssom_document_conditions(a->document) != a->installed) {
    return fail(error, GLAY_ERR_INVALID,
        "The CSSOM document's conditions were replaced behind the adapter (replace them with glay_markup_tree_set_conditions())",
        "conditions");
  }
  // The compute context the document's style queries compute in is the conditions object's, as it was when it was made:
  // a new one (the document's @property registrations changed) needs a new object.
  GMARK_CSS_Container_Interface now;
  memset(&now, 0, sizeof now);
  now.size = sizeof now;
  GMARK_CSS_Status st = gmark_cssom_document_container_interface(a->document, &now);
  if (st != GMARK_CSS_OK) {
    return container_failed(a, st, "markup failed to give the document's container interface", error);
  }
  if (now.compute_context != a->document_ci.compute_context) {
    GLAY_Result r = install(a, NULL, error);
    if (r != GLAY_OK) {
      return r;
    }
    *restyled = true;
  }
  a->source = *source;
  a->bound = true;
  if ((flags & GLAY_CONTAINERS_CHANGED) || a->source_gone) {
    a->source_gone = false;
    gmark_cssom_document_containers_changed(a->document);
  }
  if (flags & GLAY_CONTAINERS_RESTART) {
    // Starting again drops markup's cached styles, so a report with nothing in it is kept as it is.
    const GMARK_CSS_Condition_Call * call = NULL;
    size_t count = 0;
    if ((st = gmark_cssom_document_container_reads(a->document, &call)) != GMARK_CSS_OK ||
        (st = gmark_css_condition_call_read_count(call, &count)) != GMARK_CSS_OK) {
      // An incomplete report (out of memory keeping a line) is started again too.
      if (st != GMARK_CSS_E_OOM) {
        return container_failed(a, st, "markup failed to give the report of container reads", error);
      }
      count = 1;
    }
    if (count && (st = gmark_cssom_document_track_container_reads(a->document, true)) != GMARK_CSS_OK) {
      return container_failed(a, st, "markup failed to start the report of container reads again", error);
    }
  }
  return GLAY_OK;
}

static GLAY_ContainerRead read_of(const GMARK_CSS_Container_Read * line) {
  GLAY_ContainerRead r;
  memset(&r, 0, sizeof r);
  r.size = sizeof r;
  r.element = (GLAY_Node)line->element;
  r.container = (GLAY_Node)line->container;
  r.container_pseudo = line->container_pseudo;
  r.kinds = line->kinds;
  r.assumed = line->assumed;
  return r;
}

typedef struct ReadVisit {
  GLAY_ContainerReadFn visit;
  void * user;
} ReadVisit;

static bool read_visit(void * user, const GMARK_CSS_Container_Read * line) {
  const ReadVisit * v = (const ReadVisit *)user;
  GLAY_ContainerRead r = read_of(line);
  return v->visit(v->user, &r);
}

static GLAY_Result cb_container_reads(void * user, GLAY_Node container, GMARK_CSS_Container_Pseudo pseudo, uint32_t kinds,
    GLAY_ContainerReadFn visit, void * visit_user, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!visit) {
    return fail(error, GLAY_ERR_INVALID, "Reading the report needs a visitor", "visit");
  }
  const GMARK_CSS_Condition_Call * call = NULL;
  GMARK_CSS_Status st = gmark_cssom_document_container_reads(a->document, &call);
  if (st != GMARK_CSS_OK) {
    return container_failed(a, st, "markup failed to give the report of container reads", error);
  }
  if (container) {
    ReadVisit v = {visit, visit_user};
    st = gmark_css_condition_call_visit_readers(call, gmark_css_markup_handle((const GMARK_Tree_Node *)container), pseudo, kinds,
        read_visit, &v);
    return st == GMARK_CSS_OK ? GLAY_OK : container_failed(a, st, "markup failed to give the report of container reads", error);
  }
  size_t count = 0;
  if ((st = gmark_css_condition_call_read_count(call, &count)) != GMARK_CSS_OK) {
    return container_failed(a, st, "markup failed to give the report of container reads", error);
  }
  for (size_t i = 0; i < count; i++) {
    GMARK_CSS_Container_Read line;
    memset(&line, 0, sizeof line);
    line.size = sizeof line;
    if ((st = gmark_css_condition_call_read(call, i, &line)) != GMARK_CSS_OK) {
      return container_failed(a, st, "markup failed to give the report of container reads", error);
    }
    GLAY_ContainerRead r = read_of(&line);
    if (!visit(visit_user, &r)) {
      break;
    }
  }
  return GLAY_OK;
}

static GLAY_Result cb_container_style(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
    GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!out) {
    return fail(error, GLAY_ERR_INVALID, "A container style read needs an output", "out");
  }
  *out = NULL;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (!n || gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A container style is asked of an element, and this node is not one", "node");
  }
  const char * selector = NULL;
  size_t length = 0;
  switch (pseudo) {
  case GMARK_CSS_CONTAINER_NO_PSEUDO: break;
  case GMARK_CSS_CONTAINER_DETAILS_CONTENT:
    // Only an HTML details has one (the HTML Standard's rendering, "The details and summary elements").
    if (!html_details(n)) {
      return GLAY_OK;
    }
    selector = "::details-content";
    length = strlen(selector);
    break;
  default: return fail(error, GLAY_ERR_INVALID, "A container pseudo-element is outside the enumeration", "pseudo");
  }
  GMARK_CSS_Computed_Style * s = NULL;
  GMARK_CSS_Status st = gmark_cssom_document_computed_style(a->document, gmark_css_markup_handle(n), selector, length, &s);
  if (st != GMARK_CSS_OK) {
    return markup_failed(a, st, error);
  }
  *out = drawn(s);
  return GLAY_OK;
}

GLAY_Result glay_markup_tree_set_conditions(GLAY_MarkupTree * adapter, const GMARK_CSS_Conditions_Options * conditions,
    GMARK_CSSOM_Outcome * outcome, GLAY_Error * error) {
  if (!adapter || !conditions) {
    return fail(error, GLAY_ERR_INVALID, "Setting conditions needs an adapter and the conditions", adapter ? "conditions" : "adapter");
  }
  if (!adapter->registry) {
    return fail(error, GLAY_ERR_INVALID, "The adapter was made without a registry, so it does not keep the conditions", "registry");
  }
  GMARK_CSS_Conditions_Options was = adapter->base;
  bool had = adapter->has_base;
  adapter->base = *conditions;
  adapter->has_base = true;
  GLAY_Result r = install(adapter, outcome, error);
  if (r != GLAY_OK) {
    adapter->base = was;
    adapter->has_base = had;
  }
  return r;
}

GLAY_MarkupTreeOptions glay_markup_tree_options_default(void) {
  GLAY_MarkupTreeOptions o;
  memset(&o, 0, sizeof o);
  o.size = sizeof o;
  return o;
}

// The options as first published end after `allocator`.
#define OPTIONS_SIZE_V1 (offsetof(GLAY_MarkupTreeOptions, allocator) + sizeof(const GLAY_Allocator *))

GLAY_Result glay_markup_tree_create(const GLAY_MarkupTreeOptions * options, GLAY_MarkupTree ** out, GLAY_Error * error) {
  if (!options || !out) {
    return fail(error, GLAY_ERR_INVALID, "glay_markup_tree_create needs options and an output", NULL);
  }
  if (options->size < OPTIONS_SIZE_V1) {
    return fail(error, GLAY_ERR_INVALID, "The options' size is below the struct's", "size");
  }
  if (!options->document) {
    return fail(error, GLAY_ERR_INVALID, "The adapter needs the CSSOM document", "document");
  }
  if (!options->tree) {
    return fail(error, GLAY_ERR_INVALID, "The adapter needs the Markup document", "tree");
  }
  if (options->root && (gmark_tree_node_kind(options->root) != GMARK_TREE_KIND_ELEMENT
                           || gmark_tree_node_document(options->root) != options->tree)) {
    return fail(error, GLAY_ERR_INVALID, "The root is not an element of the Markup document", "root");
  }
  const GLAY_Allocator * al = options->allocator ? options->allocator : glay_allocator_default();
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)al->calloc_fn(al->ctx, 1, sizeof *a);
  if (!a) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making the adapter", NULL);
  }
  a->allocator = al;
  a->document = options->document;
  a->tree = options->tree;
  if (gmark_tree_flat_new(options->tree, &a->flat) != GMARK_TREE_OK) {
    al->free_fn(al->ctx, a);
    return fail(error, GLAY_ERR_OOM, "Out of memory making the adapter", NULL);
  }
  a->root = options->root;
  a->replaced = options->replaced;
  a->replaced_user = options->replaced_user;
#define OPTION_HAS(field) (options->size >= offsetof(GLAY_MarkupTreeOptions, field) + sizeof options->field)
  a->image = OPTION_HAS(image) ? options->image : NULL;
  a->image_user = OPTION_HAS(image_user) ? options->image_user : NULL;
  a->html_rendering = OPTION_HAS(html_rendering) ? options->html_rendering : NULL;
  a->html_rendering_user = OPTION_HAS(html_rendering_user) ? options->html_rendering_user : NULL;
  a->top_layer = OPTION_HAS(top_layer) ? options->top_layer : NULL;
  a->top_layer_user = OPTION_HAS(top_layer_user) ? options->top_layer_user : NULL;
  a->implicit_anchor = OPTION_HAS(implicit_anchor) ? options->implicit_anchor : NULL;
  a->implicit_anchor_user = OPTION_HAS(implicit_anchor_user) ? options->implicit_anchor_user : NULL;
  a->image_alpha = OPTION_HAS(image_alpha) ? options->image_alpha : NULL;
  a->image_alpha_user = OPTION_HAS(image_alpha_user) ? options->image_alpha_user : NULL;
  a->registry = OPTION_HAS(registry) ? options->registry : NULL;
  if (a->registry && OPTION_HAS(conditions) && options->conditions) {
    a->base = *options->conditions;
    a->has_base = true;
  }
#undef OPTION_HAS
  a->last_status = GMARK_CSS_OK;
  a->table.size = sizeof a->table;
  a->table.user = a;
  a->table.root = cb_root;
  a->table.parent = cb_parent;
  a->table.first_child = cb_first_child;
  a->table.next_sibling = cb_next_sibling;
  a->table.kind = cb_kind;
  a->table.style = cb_style;
  a->table.text = cb_text;
  a->table.replaced = options->replaced ? cb_replaced : NULL;
  a->table.html_name = cb_html_name;
  a->table.element_name = cb_element_name;
  a->table.counter_style = cb_counter_style;
  a->table.feature_values = cb_feature_values;
  a->table.url_shape = cb_url_shape;
  a->table.media_assumed = cb_media_assumed;
  a->table.lang = cb_lang;
  a->table.image = a->image ? cb_image : NULL;
  a->table.html_rendering = cb_html_rendering;
  a->table.style_with_parents = cb_style_with_parents;
  a->table.position_option_style = cb_position_option_style;
  a->table.position_option = cb_position_option;
  a->table.highlight_style = cb_highlight_style;
  a->table.anonymous_style = cb_anonymous_style;
  a->table.cell_spans = cb_cell_spans;
  a->table.page_style = cb_page_style;
  a->table.page_descriptor = cb_page_descriptor;
  a->table.link_target = cb_link_target;
  a->table.scroll_target = cb_scroll_target;
  a->table.scroll_states = cb_scroll_states;
  a->table.state_style = cb_state_style;
  a->table.math_attribute = cb_math_attribute;
  a->table.math_length = cb_math_length;
  a->table.viewport = cb_viewport;
  a->table.fragment_style = cb_fragment_style;
  a->table.style_in_fragments = cb_style_in_fragments;
  a->table.fragments_alike = cb_fragments_alike;
  a->table.image_alpha = a->image_alpha ? cb_image_alpha : NULL;
  a->table.top_layer = a->top_layer ? cb_top_layer : NULL;
  a->table.implicit_anchor = a->implicit_anchor ? cb_implicit_anchor : NULL;
  if (a->registry) {
    GMARK_CSS_Status st;
    GLAY_Result r;
    a->previous = gmark_cssom_document_conditions_retained(a->document);
    a->document_options = gmark_css_conditions_options_default();
    if (a->previous && (st = gmark_css_conditions_options(a->previous, &a->document_options)) != GMARK_CSS_OK) {
      r = container_failed(a, st, "markup failed to give the options of the document's conditions", error);
      glay_markup_tree_destroy(a);
      return r;
    }
    if ((r = install(a, NULL, error)) != GLAY_OK) {
      glay_markup_tree_destroy(a);
      return r;
    }
    if ((st = gmark_cssom_document_track_container_reads(a->document, true)) != GMARK_CSS_OK) {
      r = container_failed(a, st, "markup failed to start the report of container reads", error);
      glay_markup_tree_destroy(a);
      return r;
    }
    a->table.containers = cb_containers;
    a->table.container_reads = cb_container_reads;
    a->table.container_style = cb_container_style;
  }
  *out = a;
  return GLAY_OK;
}

void glay_markup_tree_destroy(GLAY_MarkupTree * adapter) {
  if (!adapter) {
    return;
  }
  shape_release(adapter);
  adapter->allocator->free_fn(adapter->allocator->ctx, adapter->marks);
  adapter->marks = NULL;
  adapter->marks_count = adapter->marks_cap = 0;
  gmark_tree_flat_free(adapter->flat);
  adapter->flat = NULL;
  if (adapter->registry) {
    // Give the document back the conditions it had (if nobody replaced the adapter's), and stop the report.
    bool kept = adapter->installed && gmark_cssom_document_conditions(adapter->document) == adapter->installed;
    if (kept) {
      // The document had none of its own: it gets markup's default conditions over its element interface, which name
      // no container interface.
      GMARK_CSS_Conditions * back = adapter->previous;
      GMARK_CSS_Conditions_Options d = gmark_css_conditions_options_default();
      d.element_interface = adapter->document_options.element_interface;
      if (back || gmark_css_conditions_new(adapter->registry, &d, &back) == GMARK_CSS_OK) {
        kept = gmark_cssom_document_set_conditions(adapter->document, back, NULL) != GMARK_CSS_OK;
        if (back != adapter->previous) {
          gmark_css_conditions_free(back);
        }
      }
    }
    (void)gmark_cssom_document_track_container_reads(adapter->document, false);
    gmark_css_conditions_free(adapter->installed);
    gmark_css_conditions_free(adapter->previous);
    if (kept) {
      // The document still evaluates with the adapter's container interface (markup could not take the old conditions
      // back, or there were none), whose `user` is the adapter: it is left allocated, answering no container from
      // here on, rather than freed under the document.
      adapter->bound = false;
      adapter->installed = adapter->previous = NULL;
      adapter->registry = NULL;
      return;
    }
  }
  adapter->allocator->free_fn(adapter->allocator->ctx, adapter);
}

const GLAY_StyledTree * glay_markup_tree_interface(const GLAY_MarkupTree * adapter) {
  return adapter ? &adapter->table : NULL;
}

GMARK_CSS_Status glay_markup_tree_last_status(const GLAY_MarkupTree * adapter) {
  return adapter ? adapter->last_status : GMARK_CSS_OK;
}
