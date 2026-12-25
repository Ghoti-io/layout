/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 */

// The styled tree's table checks and the change contract (styled.h, design.md §10).

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>

namespace {

// A two-node tree: an element with one text child.
struct Fake {
  int element = 0;
  int text = 0;
  int stranger = 0; // a node the tree says is neither kind
};

GLAY_Node f_root(void * user) {
  return &static_cast<Fake *>(user)->element;
}
GLAY_Node f_parent(void * user, GLAY_Node node) {
  Fake * f = static_cast<Fake *>(user);
  return node == &f->text ? &f->element : nullptr;
}
GLAY_Node f_first_child(void * user, GLAY_Node node) {
  Fake * f = static_cast<Fake *>(user);
  return node == &f->element ? &f->text : nullptr;
}
GLAY_Node f_next_sibling(void *, GLAY_Node) {
  return nullptr;
}
GLAY_NodeKind f_kind(void * user, GLAY_Node node) {
  Fake * f = static_cast<Fake *>(user);
  if (node == &f->element) return GLAY_NODE_ELEMENT;
  if (node == &f->text) return GLAY_NODE_TEXT;
  return static_cast<GLAY_NodeKind>(0);
}
GLAY_Result f_style(void *, GLAY_Node, GLAY_Pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error *) {
  *out = nullptr;
  *version = 0;
  return GLAY_OK;
}
GLAY_Result f_text(void *, GLAY_Node, const char ** utf8, size_t * length, uint64_t * version, GLAY_Error *) {
  *utf8 = "";
  *length = 0;
  *version = 0;
  return GLAY_OK;
}
GLAY_Result f_replaced(void *, GLAY_Node, bool * is_replaced, GLAY_Replaced *, GLAY_Error *) {
  *is_replaced = false;
  return GLAY_OK;
}

const char * f_html_name(void *, GLAY_Node) {
  return nullptr;
}

GLAY_Result f_counter_style(void *, const char *, size_t, uint32_t, const GMARK_CSS_Counter_Style ** out, uint64_t * version,
    GLAY_Error *) {
  *out = nullptr;
  *version = 0;
  return GLAY_OK;
}
const char * f_lang(void *, GLAY_Node, size_t * length, GLAY_Node *) {
  *length = 0;
  return nullptr;
}
GLAY_Result f_image(void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Value *, bool * valid, GLAY_Replaced *, GLAY_Error *) {
  *valid = false;
  return GLAY_OK;
}
GLAY_Result f_html_rendering(void *, GLAY_Node, GLAY_HtmlRendering *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_style_with_parents(void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Computed_Style *, const GMARK_CSS_Computed_Style *,
    GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error *) {
  *out = nullptr;
  *version = 0;
  return GLAY_OK;
}
GLAY_Result f_containers(void *, const GLAY_ContainerSource *, uint32_t, bool *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_container_reads(void *, GLAY_Node, GMARK_CSS_Container_Pseudo, uint32_t, GLAY_ContainerReadFn, void *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_container_style(void *, GLAY_Node, GMARK_CSS_Container_Pseudo, GMARK_CSS_Computed_Style ** out, GLAY_Error *) {
  *out = nullptr;
  return GLAY_OK;
}

GLAY_Result f_feature_values(void *, const char *, size_t, uint32_t, const GMARK_CSS_Feature_Values ** out, uint64_t * version,
    GLAY_Error *) {
  *out = nullptr;
  *version = 0;
  return GLAY_OK;
}

GLAY_Result f_media_assumed(void *, uint32_t * out, GLAY_Error *) {
  *out = 0;
  return GLAY_OK;
}

GLAY_Result f_url_shape(void *, GLAY_Node, const char *, size_t, double, double, const char ** path, size_t * path_length,
    GLAY_Error *) {
  *path = "M 0 0";
  *path_length = 5;
  return GLAY_OK;
}

GLAY_Node f_implicit_anchor(void *, GLAY_Node) {
  return nullptr;
}

uint32_t f_tree_scope_parent(void *, uint32_t) {
  return 0;
}
GLAY_Result f_position_option_style(void *, GLAY_Node, GLAY_Pseudo, size_t, const GMARK_CSS_Flow *,
    GMARK_CSS_Computed_Style ** out, GLAY_Error *) {
  *out = nullptr;
  return GLAY_OK;
}
GLAY_Result f_position_option(void *, GLAY_Node, GLAY_Pseudo, size_t * option, bool *, GLAY_Error *) {
  *option = GLAY_POSITION_OPTION_NONE;
  return GLAY_OK;
}

GLAY_Result f_highlight_style(void *, GLAY_Node, GLAY_Highlight, const char *, size_t, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error *) {
  *out = nullptr;
  *version = 0;
  return GLAY_OK;
}

GLAY_Result f_anonymous_style(void *, const GMARK_CSS_Computed_Style *, GMARK_CSS_Computed_Style ** out, GLAY_Error *) {
  *out = nullptr;
  return GLAY_OK;
}

GLAY_Result f_cell_spans(void *, GLAY_Node, uint32_t *, uint32_t *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_image_alpha(void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Value *, uint32_t, uint32_t, const uint8_t **, size_t *,
    bool * valid, GLAY_Error *) {
  *valid = false;
  return GLAY_OK;
}
GLAY_Result f_page_style(void *, const GMARK_CSS_Page_Context *, GLAY_Pseudo, const GLAY_Unit *, const GMARK_CSS_Computed_Style *,
    GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error *) {
  *out = nullptr;
  *version = 0;
  return GLAY_OK;
}
GLAY_Result f_page_descriptor(void *, const GMARK_CSS_Page_Context *, GLAY_Pseudo, const GMARK_CSS_Computed_Style *, const char *, GMARK_CSS_Atrule_Descriptor *, double *, bool * found,
    GLAY_Error *) {
  *found = false;
  return GLAY_OK;
}
GLAY_Result f_viewport(void *, const double *, uint64_t *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_link_target(void *, GLAY_Node, const GMARK_CSS_Value *, GLAY_Node *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_math_attribute(void *, GLAY_Node, const char *, const char **, size_t *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_math_length(void *, GLAY_Node, const char *, const GMARK_CSS_Computed_Style *, const GLAY_Unit *, GLAY_LengthKind *,
    GLAY_Unit *, bool *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_fragment_style(void *, GLAY_Node, uint64_t, GMARK_CSS_Computed_Style **, uint64_t *, bool *, GLAY_Error *) {
  return GLAY_OK;
}

GLAY_Result f_style_in_fragments(void *, GLAY_Node, GLAY_Pseudo, uint64_t, const GLAY_InFragment *, size_t, const GMARK_CSS_Computed_Style *,
    const GMARK_CSS_Computed_Style *, GMARK_CSS_Computed_Style **, uint64_t *, GLAY_Error *) {
  return GLAY_OK;
}
GLAY_Result f_fragments_alike(void *, uint64_t, uint64_t, bool *, GLAY_Error *) {
  return GLAY_OK;
}

GLAY_Node f_top_layer(void *, size_t) {
  return nullptr;
}
const char * f_element_name(void *, GLAY_Node, const char ** namespace_uri) {
  *namespace_uri = nullptr;
  return "div";
}

GLAY_Node f_scroll_target(void *, GLAY_Node) {
  return nullptr;
}
GLAY_Result f_scroll_states(void *, const GLAY_ScrollControl *, size_t, bool * restyled, GLAY_Error *) {
  *restyled = false;
  return GLAY_OK;
}
GLAY_Result f_state_style(void *, GLAY_Node, GLAY_Pseudo, uint32_t, GMARK_CSS_Computed_Style **, uint64_t *, GLAY_Error *) {
  return GLAY_OK;
}

GLAY_StyledTree full(Fake * f) {
  GLAY_StyledTree t;
  std::memset(&t, 0, sizeof t);
  t.size = sizeof t;
  t.user = f;
  t.root = f_root;
  t.parent = f_parent;
  t.first_child = f_first_child;
  t.next_sibling = f_next_sibling;
  t.kind = f_kind;
  t.style = f_style;
  t.text = f_text;
  t.replaced = f_replaced;
  t.html_name = f_html_name;
  t.counter_style = f_counter_style;
  t.lang = f_lang;
  t.image = f_image;
  t.html_rendering = f_html_rendering;
  t.style_with_parents = f_style_with_parents;
  t.containers = f_containers;
  t.container_reads = f_container_reads;
  t.container_style = f_container_style;
  t.feature_values = f_feature_values;
  t.media_assumed = f_media_assumed;
  t.url_shape = f_url_shape;
  t.element_name = f_element_name;
  t.top_layer = f_top_layer;
  t.implicit_anchor = f_implicit_anchor;
  t.tree_scope_parent = f_tree_scope_parent;
  t.position_option_style = f_position_option_style;
  t.position_option = f_position_option;
  t.highlight_style = f_highlight_style;
  t.anonymous_style = f_anonymous_style;
  t.cell_spans = f_cell_spans;
  t.image_alpha = f_image_alpha;
  t.page_style = f_page_style;
  t.page_descriptor = f_page_descriptor;
  t.viewport = f_viewport;
  t.link_target = f_link_target;
  t.math_attribute = f_math_attribute;
  t.math_length = f_math_length;
  t.fragment_style = f_fragment_style;
  t.style_in_fragments = f_style_in_fragments;
  t.fragments_alike = f_fragments_alike;
  t.scroll_target = f_scroll_target;
  t.scroll_states = f_scroll_states;
  t.state_style = f_state_style;
  return t;
}

void clear(GLAY_StyledTree & t, GLAY_StyledCallback cb) {
  switch (cb) {
  case GLAY_STYLED_CB_ROOT: t.root = nullptr; break;
  case GLAY_STYLED_CB_PARENT: t.parent = nullptr; break;
  case GLAY_STYLED_CB_FIRST_CHILD: t.first_child = nullptr; break;
  case GLAY_STYLED_CB_NEXT_SIBLING: t.next_sibling = nullptr; break;
  case GLAY_STYLED_CB_KIND: t.kind = nullptr; break;
  case GLAY_STYLED_CB_STYLE: t.style = nullptr; break;
  case GLAY_STYLED_CB_TEXT: t.text = nullptr; break;
  case GLAY_STYLED_CB_REPLACED: t.replaced = nullptr; break;
  case GLAY_STYLED_CB_HTML_NAME: t.html_name = nullptr; break;
  case GLAY_STYLED_CB_COUNTER_STYLE: t.counter_style = nullptr; break;
  case GLAY_STYLED_CB_LANG: t.lang = nullptr; break;
  case GLAY_STYLED_CB_IMAGE: t.image = nullptr; break;
  case GLAY_STYLED_CB_HTML_RENDERING: t.html_rendering = nullptr; break;
  case GLAY_STYLED_CB_STYLE_WITH_PARENTS: t.style_with_parents = nullptr; break;
  case GLAY_STYLED_CB_CONTAINERS: t.containers = nullptr; break;
  case GLAY_STYLED_CB_CONTAINER_READS: t.container_reads = nullptr; break;
  case GLAY_STYLED_CB_CONTAINER_STYLE: t.container_style = nullptr; break;
  case GLAY_STYLED_CB_FEATURE_VALUES: t.feature_values = nullptr; break;
  case GLAY_STYLED_CB_MEDIA_ASSUMED: t.media_assumed = nullptr; break;
  case GLAY_STYLED_CB_URL_SHAPE: t.url_shape = nullptr; break;
  case GLAY_STYLED_CB_ELEMENT_NAME: t.element_name = nullptr; break;
  case GLAY_STYLED_CB_TOP_LAYER: t.top_layer = nullptr; break;
  case GLAY_STYLED_CB_IMPLICIT_ANCHOR: t.implicit_anchor = nullptr; break;
  case GLAY_STYLED_CB_TREE_SCOPE_PARENT: t.tree_scope_parent = nullptr; break;
  case GLAY_STYLED_CB_POSITION_OPTION_STYLE: t.position_option_style = nullptr; break;
  case GLAY_STYLED_CB_POSITION_OPTION: t.position_option = nullptr; break;
  case GLAY_STYLED_CB_HIGHLIGHT_STYLE: t.highlight_style = nullptr; break;
  case GLAY_STYLED_CB_ANONYMOUS_STYLE: t.anonymous_style = nullptr; break;
  case GLAY_STYLED_CB_CELL_SPANS: t.cell_spans = nullptr; break;
  case GLAY_STYLED_CB_IMAGE_ALPHA: t.image_alpha = nullptr; break;
  case GLAY_STYLED_CB_PAGE_STYLE: t.page_style = nullptr; break;
  case GLAY_STYLED_CB_PAGE_DESCRIPTOR: t.page_descriptor = nullptr; break;
  case GLAY_STYLED_CB_LINK_TARGET: t.link_target = nullptr; break;
  case GLAY_STYLED_CB_SCROLL_TARGET: t.scroll_target = nullptr; break;
  case GLAY_STYLED_CB_SCROLL_STATES: t.scroll_states = nullptr; break;
  case GLAY_STYLED_CB_STATE_STYLE: t.state_style = nullptr; break;
  case GLAY_STYLED_CB_MATH_ATTRIBUTE: t.math_attribute = nullptr; break;
  case GLAY_STYLED_CB_MATH_LENGTH: t.math_length = nullptr; break;
  case GLAY_STYLED_CB_VIEWPORT: t.viewport = nullptr; break;
  case GLAY_STYLED_CB_FRAGMENT_STYLE: t.fragment_style = nullptr; break;
  case GLAY_STYLED_CB_STYLE_IN_FRAGMENTS: t.style_in_fragments = nullptr; break;
  case GLAY_STYLED_CB_FRAGMENTS_ALIKE: t.fragments_alike = nullptr; break;
  case GLAY_STYLED_CB_COUNT: break;
  }
}

// The size of a table that ends just before `cb`'s field, as a caller built against an older header would pass.
size_t size_before(GLAY_StyledCallback cb) {
  switch (cb) {
  case GLAY_STYLED_CB_ROOT: return offsetof(GLAY_StyledTree, root);
  case GLAY_STYLED_CB_PARENT: return offsetof(GLAY_StyledTree, parent);
  case GLAY_STYLED_CB_FIRST_CHILD: return offsetof(GLAY_StyledTree, first_child);
  case GLAY_STYLED_CB_NEXT_SIBLING: return offsetof(GLAY_StyledTree, next_sibling);
  case GLAY_STYLED_CB_KIND: return offsetof(GLAY_StyledTree, kind);
  case GLAY_STYLED_CB_STYLE: return offsetof(GLAY_StyledTree, style);
  case GLAY_STYLED_CB_TEXT: return offsetof(GLAY_StyledTree, text);
  case GLAY_STYLED_CB_REPLACED: return offsetof(GLAY_StyledTree, replaced);
  case GLAY_STYLED_CB_HTML_NAME: return offsetof(GLAY_StyledTree, html_name);
  case GLAY_STYLED_CB_COUNTER_STYLE: return offsetof(GLAY_StyledTree, counter_style);
  case GLAY_STYLED_CB_LANG: return offsetof(GLAY_StyledTree, lang);
  case GLAY_STYLED_CB_IMAGE: return offsetof(GLAY_StyledTree, image);
  case GLAY_STYLED_CB_HTML_RENDERING: return offsetof(GLAY_StyledTree, html_rendering);
  case GLAY_STYLED_CB_STYLE_WITH_PARENTS: return offsetof(GLAY_StyledTree, style_with_parents);
  case GLAY_STYLED_CB_CONTAINERS: return offsetof(GLAY_StyledTree, containers);
  case GLAY_STYLED_CB_CONTAINER_READS: return offsetof(GLAY_StyledTree, container_reads);
  case GLAY_STYLED_CB_CONTAINER_STYLE: return offsetof(GLAY_StyledTree, container_style);
  case GLAY_STYLED_CB_FEATURE_VALUES: return offsetof(GLAY_StyledTree, feature_values);
  case GLAY_STYLED_CB_MEDIA_ASSUMED: return offsetof(GLAY_StyledTree, media_assumed);
  case GLAY_STYLED_CB_URL_SHAPE: return offsetof(GLAY_StyledTree, url_shape);
  case GLAY_STYLED_CB_ELEMENT_NAME: return offsetof(GLAY_StyledTree, element_name);
  case GLAY_STYLED_CB_TOP_LAYER: return offsetof(GLAY_StyledTree, top_layer);
  case GLAY_STYLED_CB_IMPLICIT_ANCHOR: return offsetof(GLAY_StyledTree, implicit_anchor);
  case GLAY_STYLED_CB_TREE_SCOPE_PARENT: return offsetof(GLAY_StyledTree, tree_scope_parent);
  case GLAY_STYLED_CB_POSITION_OPTION_STYLE: return offsetof(GLAY_StyledTree, position_option_style);
  case GLAY_STYLED_CB_POSITION_OPTION: return offsetof(GLAY_StyledTree, position_option);
  case GLAY_STYLED_CB_HIGHLIGHT_STYLE: return offsetof(GLAY_StyledTree, highlight_style);
  case GLAY_STYLED_CB_ANONYMOUS_STYLE: return offsetof(GLAY_StyledTree, anonymous_style);
  case GLAY_STYLED_CB_CELL_SPANS: return offsetof(GLAY_StyledTree, cell_spans);
  case GLAY_STYLED_CB_IMAGE_ALPHA: return offsetof(GLAY_StyledTree, image_alpha);
  case GLAY_STYLED_CB_PAGE_STYLE: return offsetof(GLAY_StyledTree, page_style);
  case GLAY_STYLED_CB_PAGE_DESCRIPTOR: return offsetof(GLAY_StyledTree, page_descriptor);
  case GLAY_STYLED_CB_LINK_TARGET: return offsetof(GLAY_StyledTree, link_target);
  case GLAY_STYLED_CB_MATH_ATTRIBUTE: return offsetof(GLAY_StyledTree, math_attribute);
  case GLAY_STYLED_CB_MATH_LENGTH: return offsetof(GLAY_StyledTree, math_length);
  case GLAY_STYLED_CB_VIEWPORT: return offsetof(GLAY_StyledTree, viewport);
  case GLAY_STYLED_CB_FRAGMENT_STYLE: return offsetof(GLAY_StyledTree, fragment_style);
  case GLAY_STYLED_CB_STYLE_IN_FRAGMENTS: return offsetof(GLAY_StyledTree, style_in_fragments);
  case GLAY_STYLED_CB_FRAGMENTS_ALIKE: return offsetof(GLAY_StyledTree, fragments_alike);
  case GLAY_STYLED_CB_SCROLL_TARGET: return offsetof(GLAY_StyledTree, scroll_target);
  case GLAY_STYLED_CB_SCROLL_STATES: return offsetof(GLAY_StyledTree, scroll_states);
  case GLAY_STYLED_CB_STATE_STYLE: return offsetof(GLAY_StyledTree, state_style);
  case GLAY_STYLED_CB_COUNT: break;
  }
  return 0;
}

GLAY_Replaced replaced_ok() {
  GLAY_Replaced r;
  std::memset(&r, 0, sizeof r);
  r.size = sizeof r;
  bool c = false;
  r.has_natural_width = true;
  r.natural_width = glay_unit_from_raw(64 * 300, &c);
  r.has_natural_height = true;
  r.natural_height = glay_unit_from_raw(64 * 150, &c);
  r.has_natural_ratio = true;
  r.ratio_width = 2.0;
  r.ratio_height = 1.0;
  return r;
}

} // namespace

TEST(StyledTree, CallbackNames) {
  const char * want[] = {"root", "parent", "first_child", "next_sibling", "kind", "style", "text", "replaced", "html_name",
      "counter_style", "lang", "image", "html_rendering", "style_with_parents", "containers", "container_reads", "container_style",
      "feature_values", "media_assumed", "url_shape", "element_name", "top_layer", "implicit_anchor", "tree_scope_parent",
      "position_option_style", "position_option", "highlight_style",
      "anonymous_style", "cell_spans", "image_alpha", "page_style", "page_descriptor", "link_target",
      "math_attribute", "math_length", "viewport", "fragment_style", "style_in_fragments", "fragments_alike",
      "scroll_target", "scroll_states", "state_style"};
  ASSERT_EQ(sizeof want / sizeof want[0], static_cast<size_t>(GLAY_STYLED_CB_COUNT));
  for (int i = 0; i < GLAY_STYLED_CB_COUNT; ++i) {
    EXPECT_STREQ(glay_styled_callback_name(static_cast<GLAY_StyledCallback>(i)), want[i]);
  }
  EXPECT_STREQ(glay_styled_callback_name(GLAY_STYLED_CB_COUNT), "unknown");
  EXPECT_STREQ(glay_styled_callback_name(static_cast<GLAY_StyledCallback>(-1)), "unknown");
}

TEST(StyledTree, HasReadsNoFieldBeyondTheSize) {
  Fake f;
  GLAY_StyledTree t = full(&f);
  for (int i = 0; i < GLAY_STYLED_CB_COUNT; ++i) {
    GLAY_StyledCallback cb = static_cast<GLAY_StyledCallback>(i);
    EXPECT_TRUE(glay_styled_tree_has(&t, cb)) << glay_styled_callback_name(cb);
    // Set, but outside the size the caller gave: the same as absent.
    GLAY_StyledTree older = t;
    older.size = size_before(cb);
    EXPECT_FALSE(glay_styled_tree_has(&older, cb)) << glay_styled_callback_name(cb);
    // Inside the size, but NULL.
    GLAY_StyledTree cleared = t;
    clear(cleared, cb);
    EXPECT_FALSE(glay_styled_tree_has(&cleared, cb)) << glay_styled_callback_name(cb);
  }
  EXPECT_FALSE(glay_styled_tree_has(nullptr, GLAY_STYLED_CB_ROOT));
  EXPECT_FALSE(glay_styled_tree_has(&t, GLAY_STYLED_CB_COUNT));
  EXPECT_FALSE(glay_styled_tree_has(&t, static_cast<GLAY_StyledCallback>(-1)));
}

TEST(StyledTree, CheckNamesEachMissingCallback) {
  Fake f;
  GLAY_StyledTree t = full(&f);
  GLAY_Error e{};
  EXPECT_EQ(glay_styled_tree_check(&t, &e), GLAY_OK);
  for (int i = 0; i < GLAY_STYLED_CB_COUNT; ++i) {
    GLAY_StyledCallback cb = static_cast<GLAY_StyledCallback>(i);
    GLAY_StyledTree missing = t;
    clear(missing, cb);
    if (cb == GLAY_STYLED_CB_MATH_ATTRIBUTE || cb == GLAY_STYLED_CB_MATH_LENGTH) {
      // The two for MathML's attributes go together.
      GLAY_StyledTree neither = missing;
      clear(neither, GLAY_STYLED_CB_MATH_ATTRIBUTE);
      clear(neither, GLAY_STYLED_CB_MATH_LENGTH);
      EXPECT_EQ(glay_styled_tree_check(&neither, nullptr), GLAY_OK);
    }
    e = GLAY_Error{};
    GLAY_Result got = glay_styled_tree_check(&missing, &e);
    if (cb == GLAY_STYLED_CB_REPLACED || cb == GLAY_STYLED_CB_HTML_NAME || cb == GLAY_STYLED_CB_COUNTER_STYLE ||
        cb == GLAY_STYLED_CB_LANG || cb == GLAY_STYLED_CB_IMAGE || cb == GLAY_STYLED_CB_HTML_RENDERING ||
        cb == GLAY_STYLED_CB_STYLE_WITH_PARENTS || cb == GLAY_STYLED_CB_CONTAINERS || cb == GLAY_STYLED_CB_CONTAINER_READS ||
        cb == GLAY_STYLED_CB_CONTAINER_STYLE || cb == GLAY_STYLED_CB_FEATURE_VALUES || cb == GLAY_STYLED_CB_MEDIA_ASSUMED ||
        cb == GLAY_STYLED_CB_URL_SHAPE || cb == GLAY_STYLED_CB_ELEMENT_NAME || cb == GLAY_STYLED_CB_TOP_LAYER ||
        cb == GLAY_STYLED_CB_IMPLICIT_ANCHOR || cb == GLAY_STYLED_CB_TREE_SCOPE_PARENT ||
        cb == GLAY_STYLED_CB_POSITION_OPTION_STYLE || cb == GLAY_STYLED_CB_POSITION_OPTION || cb == GLAY_STYLED_CB_HIGHLIGHT_STYLE ||
        cb == GLAY_STYLED_CB_ANONYMOUS_STYLE || cb == GLAY_STYLED_CB_CELL_SPANS || cb == GLAY_STYLED_CB_IMAGE_ALPHA ||
        cb == GLAY_STYLED_CB_PAGE_STYLE || cb == GLAY_STYLED_CB_PAGE_DESCRIPTOR || cb == GLAY_STYLED_CB_LINK_TARGET || cb == GLAY_STYLED_CB_VIEWPORT ||
        cb == GLAY_STYLED_CB_FRAGMENT_STYLE || cb == GLAY_STYLED_CB_STYLE_IN_FRAGMENTS || cb == GLAY_STYLED_CB_FRAGMENTS_ALIKE ||
        cb == GLAY_STYLED_CB_SCROLL_TARGET || cb == GLAY_STYLED_CB_SCROLL_STATES || cb == GLAY_STYLED_CB_STATE_STYLE) {
      EXPECT_EQ(got, GLAY_OK) << glay_styled_callback_name(cb) << " is optional";
      continue;
    }
    EXPECT_EQ(got, GLAY_ERR_UNSUPPORTED) << glay_styled_callback_name(cb);
    EXPECT_EQ(e.result, GLAY_ERR_UNSUPPORTED);
    ASSERT_NE(e.field, nullptr);
    EXPECT_STREQ(e.field, glay_styled_callback_name(cb));
  }
}

TEST(StyledTree, CheckTakesAnOlderTableWithoutReplaced) {
  Fake f;
  GLAY_StyledTree t = full(&f);
  t.size = size_before(GLAY_STYLED_CB_REPLACED);
  EXPECT_EQ(glay_styled_tree_check(&t, nullptr), GLAY_OK);
  // One that ends before `text` is missing a callback a layout needs.
  t.size = size_before(GLAY_STYLED_CB_TEXT);
  GLAY_Error e{};
  EXPECT_EQ(glay_styled_tree_check(&t, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "text");
}

TEST(StyledTree, CheckRefusesNoTableAndATooSmallSize) {
  GLAY_Error e{};
  EXPECT_EQ(glay_styled_tree_check(nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_NE(e.message, nullptr);
  Fake f;
  GLAY_StyledTree t = full(&f);
  t.size = offsetof(GLAY_StyledTree, user);
  e = GLAY_Error{};
  EXPECT_EQ(glay_styled_tree_check(&t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "size");
  t.size = 0;
  EXPECT_EQ(glay_styled_tree_check(&t, &e), GLAY_ERR_INVALID);
}

TEST(Replaced, AcceptsWhatContentCanMeasure) {
  GLAY_Replaced r = replaced_ok();
  EXPECT_EQ(glay_replaced_check(&r, nullptr), GLAY_OK);
  // Nothing at all: content with no natural dimensions is allowed (the fallback is layout's).
  GLAY_Replaced none;
  std::memset(&none, 0, sizeof none);
  none.size = sizeof none;
  EXPECT_EQ(glay_replaced_check(&none, nullptr), GLAY_OK);
  // A ratio alone (an SVG image with a viewBox and no size), and zero sizes.
  GLAY_Replaced ratio_only = none;
  ratio_only.has_natural_ratio = true;
  ratio_only.ratio_width = 16;
  ratio_only.ratio_height = 9;
  EXPECT_EQ(glay_replaced_check(&ratio_only, nullptr), GLAY_OK);
  GLAY_Replaced zero = r;
  zero.natural_width = glay_unit_zero();
  zero.natural_height = glay_unit_zero();
  EXPECT_EQ(glay_replaced_check(&zero, nullptr), GLAY_OK);
  // An absent field is not read, whatever it holds.
  GLAY_Replaced unread = none;
  bool c = false;
  unread.natural_width = glay_unit_from_raw(-1, &c);
  unread.natural_height = glay_unit_from_raw(-1, &c);
  unread.ratio_width = std::nan("");
  unread.ratio_height = -1;
  EXPECT_EQ(glay_replaced_check(&unread, nullptr), GLAY_OK);
  // The fields after `version` are not read when the caller's size stops before them, nor when their flag is clear.
  GLAY_Replaced v1 = none;
  v1.size = offsetof(GLAY_Replaced, version) + sizeof v1.version;
  v1.has_baseline = true;
  v1.baseline = glay_unit_from_raw(-1, &c);
  v1.has_resolution = true;
  v1.resolution = -1.0;
  EXPECT_EQ(glay_replaced_check(&v1, nullptr), GLAY_OK);
  GLAY_Replaced unflagged = none;
  unflagged.baseline = glay_unit_from_raw(-1, &c);
  unflagged.resolution = -1.0;
  unflagged.frame_width = glay_unit_from_raw(-1, &c);
  EXPECT_EQ(glay_replaced_check(&unflagged, nullptr), GLAY_OK);
}

TEST(Replaced, RefusesEachBadFieldByName) {
  GLAY_Error e{};
  EXPECT_EQ(glay_replaced_check(nullptr, &e), GLAY_ERR_INVALID);
  bool c = false;
  struct Case {
    const char * field;
    void (*spoil)(GLAY_Replaced &);
  };
  static const Case cases[] = {
      {"size", [](GLAY_Replaced & r) { r.size = offsetof(GLAY_Replaced, version); }},
      {"natural_width", [](GLAY_Replaced & r) { bool k = false; r.natural_width = glay_unit_from_raw(-1, &k); }},
      {"natural_height", [](GLAY_Replaced & r) { bool k = false; r.natural_height = glay_unit_from_raw(-64, &k); }},
      {"ratio_width", [](GLAY_Replaced & r) { r.ratio_width = 0.0; }},
      {"ratio_width", [](GLAY_Replaced & r) { r.ratio_width = -2.0; }},
      {"ratio_width", [](GLAY_Replaced & r) { r.ratio_width = std::nan(""); }},
      {"ratio_width", [](GLAY_Replaced & r) { r.ratio_width = std::numeric_limits<double>::infinity(); }},
      {"ratio_height", [](GLAY_Replaced & r) { r.ratio_height = 0.0; }},
      {"ratio_height", [](GLAY_Replaced & r) { r.ratio_height = -0.0; }},
      {"ratio_height", [](GLAY_Replaced & r) { r.ratio_height = std::nan(""); }},
      {"ratio_height", [](GLAY_Replaced & r) { r.ratio_height = std::numeric_limits<double>::infinity(); }},
      {"baseline", [](GLAY_Replaced & r) { bool k = false; r.has_baseline = true; r.baseline = glay_unit_from_raw(-1, &k); }},
      {"resolution", [](GLAY_Replaced & r) { r.has_resolution = true; r.resolution = 0.0; }},
      {"resolution", [](GLAY_Replaced & r) { r.has_resolution = true; r.resolution = std::nan(""); }},
      {"resolution", [](GLAY_Replaced & r) { r.has_resolution = true; r.resolution = std::numeric_limits<double>::infinity(); }},
      {"frame_width", [](GLAY_Replaced & r) { bool k = false; r.has_frame_size = true; r.frame_width = glay_unit_from_raw(-1, &k); }},
      {"frame_height", [](GLAY_Replaced & r) { bool k = false; r.has_frame_size = true; r.frame_height = glay_unit_from_raw(-1, &k); }},
  };
  (void)c;
  for (const Case & k : cases) {
    GLAY_Replaced r = replaced_ok();
    k.spoil(r);
    e = GLAY_Error{};
    EXPECT_EQ(glay_replaced_check(&r, &e), GLAY_ERR_INVALID) << k.field;
    ASSERT_NE(e.field, nullptr) << k.field;
    EXPECT_STREQ(e.field, k.field);
  }
}

TEST(Change, EnvironmentStandsAloneWithNoNode) {
  Fake f;
  GLAY_StyledTree t = full(&f);
  GLAY_Change env{nullptr, GLAY_CHANGE_ENVIRONMENT};
  EXPECT_EQ(glay_change_check(&t, &env, nullptr), GLAY_OK);
  // The tree is not consulted for an environment change, so none is needed.
  EXPECT_EQ(glay_change_check(nullptr, &env, nullptr), GLAY_OK);
  GLAY_Error e{};
  GLAY_Change with_node{&f.element, GLAY_CHANGE_ENVIRONMENT};
  EXPECT_EQ(glay_change_check(&t, &with_node, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "node");
  GLAY_Change mixed{nullptr, GLAY_CHANGE_ENVIRONMENT | GLAY_CHANGE_STYLE};
  e = GLAY_Error{};
  EXPECT_EQ(glay_change_check(&t, &mixed, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "reasons");
}

TEST(Change, ReasonsAreDefinedBits) {
  Fake f;
  GLAY_StyledTree t = full(&f);
  GLAY_Error e{};
  EXPECT_EQ(glay_change_check(&t, nullptr, &e), GLAY_ERR_INVALID);
  GLAY_Change none{&f.element, 0};
  e = GLAY_Error{};
  EXPECT_EQ(glay_change_check(&t, &none, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "reasons");
  for (uint32_t bit = GLAY_CHANGE_ALL + 1; bit != 0; bit <<= 1) {
    if ((bit & GLAY_CHANGE_ALL) != 0) continue;
    GLAY_Change undefined{&f.element, GLAY_CHANGE_STYLE | bit};
    e = GLAY_Error{};
    EXPECT_EQ(glay_change_check(&t, &undefined, &e), GLAY_ERR_INVALID) << bit;
    EXPECT_STREQ(e.field, "reasons");
  }
}

TEST(Change, EachReasonNamesANodeOfItsKind) {
  Fake f;
  GLAY_StyledTree t = full(&f);
  const uint32_t element_reasons[] = {GLAY_CHANGE_STYLE, GLAY_CHANGE_CHILDREN, GLAY_CHANGE_REPLACED, GLAY_CHANGE_CONTAINER_SIZE,
      GLAY_CHANGE_STYLE | GLAY_CHANGE_CHILDREN | GLAY_CHANGE_REPLACED | GLAY_CHANGE_CONTAINER_SIZE};
  GLAY_Error e{};
  for (uint32_t r : element_reasons) {
    GLAY_Change on_element{&f.element, r};
    EXPECT_EQ(glay_change_check(&t, &on_element, nullptr), GLAY_OK) << r;
    GLAY_Change on_text{&f.text, r};
    e = GLAY_Error{};
    EXPECT_EQ(glay_change_check(&t, &on_text, &e), GLAY_ERR_INVALID) << r;
    EXPECT_STREQ(e.field, "reasons");
    GLAY_Change no_node{nullptr, r};
    e = GLAY_Error{};
    EXPECT_EQ(glay_change_check(&t, &no_node, &e), GLAY_ERR_INVALID) << r;
    EXPECT_STREQ(e.field, "node");
  }
  GLAY_Change text{&f.text, GLAY_CHANGE_TEXT};
  EXPECT_EQ(glay_change_check(&t, &text, nullptr), GLAY_OK);
  GLAY_Change text_on_element{&f.element, GLAY_CHANGE_TEXT};
  e = GLAY_Error{};
  EXPECT_EQ(glay_change_check(&t, &text_on_element, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "reasons");
  GLAY_Change text_and_style_on_element{&f.element, GLAY_CHANGE_TEXT | GLAY_CHANGE_STYLE};
  e = GLAY_Error{};
  EXPECT_EQ(glay_change_check(&t, &text_and_style_on_element, &e), GLAY_ERR_INVALID);
  GLAY_Change stranger{&f.stranger, GLAY_CHANGE_STYLE};
  e = GLAY_Error{};
  EXPECT_EQ(glay_change_check(&t, &stranger, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "node");
}

TEST(Change, ANodeChangeNeedsATreeThatCanSayItsKind) {
  Fake f;
  GLAY_StyledTree t = full(&f);
  GLAY_Change style{&f.element, GLAY_CHANGE_STYLE};
  GLAY_Error e{};
  EXPECT_EQ(glay_change_check(nullptr, &style, &e), GLAY_ERR_INVALID);
  t.kind = nullptr;
  e = GLAY_Error{};
  EXPECT_EQ(glay_change_check(&t, &style, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "kind");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
