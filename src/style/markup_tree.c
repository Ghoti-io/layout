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

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/markup_tree.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_cssom_computed.h>
#include <ghoti.io/markup/css/css_html_hints.h>
#include <ghoti.io/markup/css/css_markup.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct GLAY_MarkupTree {
  GLAY_StyledTree table; // first, so the table's `user` is the adapter
  const GLAY_Allocator * allocator;
  GMARK_CSSOM_Document * document;
  const GMARK_Tree_Document * tree;
  const GMARK_Tree_Node * root; // NULL: the document element, read at each call
  GLAY_MarkupReplacedFn replaced;
  void * replaced_user;
  GLAY_MarkupImageFn image;
  void * image_user;
  GLAY_MarkupHtmlRenderingFn html_rendering;
  void * html_rendering_user;
  GMARK_CSS_Status last_status;
};

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
  return result;
}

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

static const GMARK_Tree_Node * skip_hidden(const GMARK_Tree_Node * n) {
  while (n && !visible(n)) {
    n = gmark_tree_node_next_sibling(n);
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
  const GMARK_Tree_Node * p = gmark_tree_node_parent(n);
  return gmark_tree_node_kind(p) == GMARK_TREE_KIND_ELEMENT ? p : NULL;
}

static GLAY_Node cb_first_child(void * user, GLAY_Node node) {
  (void)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)node;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return NULL;
  }
  return skip_hidden(gmark_tree_node_first_child(n));
}

static GLAY_Node cb_next_sibling(void * user, GLAY_Node node) {
  const GLAY_MarkupTree * a = (const GLAY_MarkupTree *)user;
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)node;
  if (!n || n == root_of(a)) {
    return NULL; // the root's siblings are outside the laid-out tree
  }
  return skip_hidden(gmark_tree_node_next_sibling(n));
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
static const char * pseudo_selector(GLAY_Pseudo pseudo, size_t * length) {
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
  }
  *length = s ? strlen(s) : 0;
  return s;
}

static GLAY_Result cb_style(void * user, GLAY_Node element, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error * error) {
  GLAY_MarkupTree * a = (GLAY_MarkupTree *)user;
  if (!out || !version) {
    return fail(error, GLAY_ERR_INVALID, "A style read needs an output and a version", NULL);
  }
  if ((int)pseudo < (int)GLAY_PSEUDO_NONE || (int)pseudo > (int)GLAY_PSEUDO_AFTER_MARKER) {
    return fail(error, GLAY_ERR_INVALID, "A pseudo-element kind is outside the enumeration", "pseudo");
  }
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A style is asked of an element, and this node is not one", "node");
  }
  if (pseudo == GLAY_PSEUDO_BACKDROP) {
    // A ::backdrop exists only for an element in the top layer (CSS Positioned Layout 4), which is the caller's state
    // and comes with positioning; markup has no top layer and styles a ::backdrop of any element. No element here is
    // in the top layer, so none originates one.
    *out = NULL;
    *version = 0;
    return GLAY_OK;
  }
  size_t length = 0;
  const char * selector = pseudo_selector(pseudo, &length);
  const void * handle = gmark_css_markup_handle(n);
  uint64_t v = 0;
  GMARK_CSS_Status st = gmark_cssom_document_computed_style_version(a->document, handle, selector, length, &v);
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
  *out = s;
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
  if ((int)pseudo < (int)GLAY_PSEUDO_NONE || (int)pseudo > (int)GLAY_PSEUDO_AFTER_MARKER) {
    return fail(error, GLAY_ERR_INVALID, "A pseudo-element kind is outside the enumeration", "pseudo");
  }
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "A style is asked of an element, and this node is not one", "node");
  }
  if (!parent && !first_line_parent) {
    return cb_style(user, element, pseudo, out, version, error);
  }
  if (pseudo == GLAY_PSEUDO_BACKDROP) {
    *out = NULL; // as cb_style: no element here is in the top layer
    *version = 0;
    return GLAY_OK;
  }
  size_t length = 0;
  const char * selector = pseudo_selector(pseudo, &length);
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
  *out = s;
  *version = v;
  return GLAY_OK;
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

/* The HTML Standard's rendering rules that markup reports and no computed value carries: the alignment of an `align`
   attribute or a `center` element (gmark_css_html_alignment(), asked only of an element that has one, through an
   element interface made for the call so that nothing it caches outlives a change of the tree), and a vertical
   `marquee` (Rendering, "The marquee element": `direction` is an enumerated attribute whose up and down states are
   its two keywords). Then the caller's part. */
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

/* The content language (HTML 3.2.6.2, XML 1.0 2.12): the `xml:lang` or, on an HTML element, the `lang` attribute of the
   element or its nearest ancestor that has one, `xml:lang` first where an element has both; "" for an empty one, which
   says the language is unknown. */
static const char * cb_lang(void * user, GLAY_Node element, size_t * length) {
  const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)element;
  (void)user;
  *length = 0;
  for (; n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT; n = gmark_tree_node_parent(n)) {
    GMARK_Tree_Attribute at;
    const char * ns = gmark_tree_element_namespace(n);
    if (gmark_tree_element_get_attribute(n, GMARK_TREE_NS_XML, "lang", &at) ||
        (ns && strcmp(ns, GMARK_TREE_NS_HTML) == 0 && gmark_tree_element_get_attribute(n, NULL, "lang", &at))) {
      *length = at.value_length;
      return at.value_length ? at.value : NULL;
    }
  }
  return NULL;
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
  a->root = options->root;
  a->replaced = options->replaced;
  a->replaced_user = options->replaced_user;
#define OPTION_HAS(field) (options->size >= offsetof(GLAY_MarkupTreeOptions, field) + sizeof options->field)
  a->image = OPTION_HAS(image) ? options->image : NULL;
  a->image_user = OPTION_HAS(image_user) ? options->image_user : NULL;
  a->html_rendering = OPTION_HAS(html_rendering) ? options->html_rendering : NULL;
  a->html_rendering_user = OPTION_HAS(html_rendering_user) ? options->html_rendering_user : NULL;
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
  a->table.counter_style = cb_counter_style;
  a->table.lang = cb_lang;
  a->table.image = a->image ? cb_image : NULL;
  a->table.html_rendering = cb_html_rendering;
  a->table.style_with_parents = cb_style_with_parents;
  *out = a;
  return GLAY_OK;
}

void glay_markup_tree_destroy(GLAY_MarkupTree * adapter) {
  if (!adapter) {
    return;
  }
  adapter->allocator->free_fn(adapter->allocator->ctx, adapter);
}

const GLAY_StyledTree * glay_markup_tree_interface(const GLAY_MarkupTree * adapter) {
  return adapter ? &adapter->table : NULL;
}

GMARK_CSS_Status glay_markup_tree_last_status(const GLAY_MarkupTree * adapter) {
  return adapter ? adapter->last_status : GMARK_CSS_OK;
}
