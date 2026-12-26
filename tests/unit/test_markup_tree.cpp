/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 */

// The styled tree of a Markup document (markup_tree.h, design.md §10): the tree as markup holds it, styles from the CSSOM
// document's cache with their versions, text, replaced content, and every refusal by name.

extern "C" {
#include "../../src/math/embellish_internal.h"
#include "../../src/style/refusal_internal.h"
}

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/tree.h>

#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace {

const GMARK_CSS_Registry * registry() {
  static GMARK_CSS_Registry * r = [] {
    GMARK_CSS_Registry * out = nullptr;
    EXPECT_EQ(gmark_css_registry_new(nullptr, &out), GMARK_CSS_OK);
    return out;
  }();
  return r;
}

const char * kPage =
    "<!DOCTYPE html><html><head><style>"
    "#a{width:120px} #a::before{content:'b';width:7px} #a.wide{width:300px} #b{margin-left:5px} p{width:50%}"
    "</style></head><body><!--c--><div id=a>x<?pi?>y<span id=b>z</span></div><p id=t>t</p></body></html>";

// A Markup page, its CSSOM document with markup's element interface over it, the binding that keeps its sheets, and the adapter.
struct Page {
  GMARK_Tree_Document * markup = nullptr;
  GMARK_CSS_Markup_Adapter * css = nullptr;
  GMARK_CSS_Selector_Match_Options mo{};
  GMARK_CSSOM_Document * doc = nullptr;
  GMARK_CSSOM_Markup_Binding * binding = nullptr;
  GLAY_MarkupTree * adapter = nullptr;
  std::set<const void *> unrendered;

  static uint32_t element_state(void * user, const void * element) {
    const Page * p = static_cast<const Page *>(user);
    return p->unrendered.count(element) ? 0u : GMARK_CSSOM_ELEMENT_STATE_ALL;
  }

  explicit Page(const std::string & html = kPage, const std::function<void(GLAY_MarkupTreeOptions &)> & tweak = nullptr,
      bool element_interface = true) {
    GMARK_HTML_Result hr;
    std::memset(&hr, 0, sizeof hr);
    GMARK_HTML_Parse_Options po = gmark_html_parse_options_default();
    po.declarative_shadow_roots = true;
    EXPECT_EQ(gmark_html_parse(html.data(), html.size(), &po, &markup, &hr), GMARK_HTML_OK);
    gmark_html_result_free(&hr);
    EXPECT_EQ(gmark_css_markup_adapter_new(markup, nullptr, &css), GMARK_CSS_OK);
    mo = gmark_css_markup_match_options(css);
    GMARK_CSSOM_Config c = gmark_cssom_config_default();
    c.registry = registry();
    if (element_interface) {
      c.element_interface = gmark_css_markup_interface(css);
    }
    c.match_options = &mo;
    c.tree_version = &gmark_cssom_markup_tree_version;
    c.tree_version_user = markup;
    c.element_state = &Page::element_state;
    c.element_state_user = this;
    EXPECT_EQ(gmark_cssom_document_new(&c, &doc), GMARK_CSS_OK);
    GMARK_CSSOM_Markup_Options bo = gmark_cssom_markup_options_default();
    bo.shadow_trees = true;
    EXPECT_EQ(gmark_cssom_markup_binding_new(doc, gmark_cssom_document_scope(doc), markup, &bo, &binding), GMARK_CSS_OK);
    sync();
    GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
    o.document = doc;
    o.tree = markup;
    if (tweak) {
      tweak(o);
    }
    EXPECT_EQ(glay_markup_tree_create(&o, &adapter, nullptr), GLAY_OK);
  }
  Page(const Page &) = delete;
  Page & operator=(const Page &) = delete;
  ~Page() {
    glay_markup_tree_destroy(adapter);
    gmark_cssom_markup_binding_free(binding);
    gmark_cssom_document_release(doc);
    gmark_css_markup_adapter_free(css);
    gmark_tree_document_free(markup);
  }
  void sync() {
    EXPECT_EQ(gmark_cssom_markup_sync(binding, nullptr), GMARK_CSS_OK);
  }
  GMARK_Tree_Node * el(const char * selector) const {
    GMARK_Tree_Node * n = nullptr;
    EXPECT_EQ(gmark_tree_query_selector(gmark_tree_document_root(markup), selector, std::strlen(selector), nullptr, &n, nullptr), GMARK_TREE_OK);
    EXPECT_NE(n, nullptr) << selector;
    return n;
  }
  const GLAY_StyledTree * t() const {
    return glay_markup_tree_interface(adapter);
  }
};

// A computed value in px, or NaN.
double px_of(const GMARK_CSS_Computed_Style * s, const char * property) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, gmark_css_registry_find_property(registry(), property, std::strlen(property)));
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  return v && v->kind == GMARK_CSS_VAL_DIMENSION && v->unit == GMARK_CSS_UNIT_PX ? v->number : NAN;
}

// One node of a pre-order walk through the interface: its depth, and the element's name or the text.
std::string describe(const GLAY_StyledTree * t, GLAY_Node n) {
  if (t->kind(t->user, n) == GLAY_NODE_ELEMENT) {
    const char * name = gmark_tree_element_local_name(static_cast<const GMARK_Tree_Node *>(n));
    return std::string("<") + (name ? name : "?") + ">";
  }
  const char * s = nullptr;
  size_t len = 0;
  uint64_t v = 0;
  EXPECT_EQ(t->text(t->user, n, &s, &len, &v, nullptr), GLAY_OK);
  return std::string("'") + std::string(s, len) + "'";
}

// Walk with the interface only, checking that every node's parent is the one the walk came from.
std::vector<std::string> walk(const GLAY_StyledTree * t) {
  std::vector<std::string> out;
  struct Item {
    GLAY_Node node;
    GLAY_Node parent;
    int depth;
  };
  std::vector<Item> stack;
  GLAY_Node r = t->root(t->user);
  if (r) stack.push_back({r, nullptr, 0});
  while (!stack.empty()) {
    Item it = stack.back();
    stack.pop_back();
    EXPECT_EQ(t->parent(t->user, it.node), it.parent) << describe(t, it.node);
    out.push_back(std::string(static_cast<size_t>(it.depth), ' ') + describe(t, it.node));
    std::vector<GLAY_Node> kids;
    for (GLAY_Node c = t->first_child(t->user, it.node); c; c = t->next_sibling(t->user, c)) kids.push_back(c);
    for (auto k = kids.rbegin(); k != kids.rend(); ++k) stack.push_back({*k, it.node, it.depth + 1});
  }
  return out;
}

GLAY_Unit width_of(const Page & p, GLAY_Node n, GLAY_Pseudo pseudo, const char * property = "width", double basis = -1) {
  const GLAY_StyledTree * t = p.t();
  GMARK_CSS_Computed_Style * s = nullptr;
  uint64_t v = 0;
  EXPECT_EQ(t->style(t->user, n, pseudo, &s, &v, nullptr), GLAY_OK);
  EXPECT_NE(s, nullptr);
  GLAY_Unit out = glay_unit_zero();
  if (!s) return out;
  const GMARK_CSS_Value * val = gmark_css_computed_root(s, gmark_css_registry_find_property(registry(), property, std::strlen(property)));
  EXPECT_NE(val, nullptr);
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  bool c = false;
  GLAY_Unit b = glay_unit_zero();
  if (basis >= 0) {
    EXPECT_TRUE(glay_unit_from_px(basis, &b, &c));
  }
  EXPECT_EQ(glay_length_resolve(val, basis >= 0 ? &b : nullptr, 1.0, &out, &kind, &c, nullptr), GLAY_OK);
  EXPECT_EQ(kind, GLAY_LENGTH_RESOLVED);
  gmark_css_computed_free(s);
  return out;
}

GLAY_Unit px(double v) {
  GLAY_Unit u = glay_unit_zero();
  bool c = false;
  EXPECT_TRUE(glay_unit_from_px(v, &u, &c));
  return u;
}

uint64_t version_of(const Page & p, GLAY_Node n, GLAY_Pseudo pseudo = GLAY_PSEUDO_NONE) {
  const GLAY_StyledTree * t = p.t();
  GMARK_CSS_Computed_Style * s = nullptr;
  uint64_t v = 0;
  EXPECT_EQ(t->style(t->user, n, pseudo, &s, &v, nullptr), GLAY_OK);
  gmark_css_computed_free(s);
  return v;
}

} // namespace

TEST(MarkupTree, TheTableIsWhole) {
  Page p;
  ASSERT_NE(p.adapter, nullptr);
  GLAY_Error e{};
  EXPECT_EQ(glay_styled_tree_check(p.t(), &e), GLAY_OK) << (e.field ? e.field : "");
  EXPECT_FALSE(glay_styled_tree_has(p.t(), GLAY_STYLED_CB_REPLACED)) << "no replaced callback was given";
  EXPECT_EQ(glay_markup_tree_interface(nullptr), nullptr);
  EXPECT_EQ(glay_markup_tree_last_status(p.adapter), GMARK_CSS_OK);
}

TEST(MarkupTree, ElementsAndTextInTreeOrderAndNothingElse) {
  Page p;
  // The comment and the processing instruction (a comment, in HTML) are not nodes; the style element's text is.
  const std::vector<std::string> want = {
      "<html>", " <head>", "  <style>",
      "   '#a{width:120px} #a::before{content:'b';width:7px} #a.wide{width:300px} #b{margin-left:5px} p{width:50%}'",
      " <body>", "  <div>", "   'x'", "   'y'", "   <span>", "    'z'", "  <p>", "   't'"};
  EXPECT_EQ(walk(p.t()), want);
  const GLAY_StyledTree * t = p.t();
  GLAY_Node text = t->first_child(t->user, p.el("#a"));
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(t->kind(t->user, text), GLAY_NODE_TEXT);
  EXPECT_EQ(t->first_child(t->user, text), nullptr) << "a text node has no children";
  EXPECT_EQ(t->next_sibling(t->user, t->root(t->user)), nullptr);
}

TEST(MarkupTree, ARootConfinesTheTree) {
  GMARK_Tree_Node * a = nullptr;
  Page p(kPage, [&](GLAY_MarkupTreeOptions & o) {
    // Found before the adapter is made, from the same document.
    GMARK_Tree_Node * n = nullptr;
    EXPECT_EQ(gmark_tree_query_selector(gmark_tree_document_root(o.tree), "#a", 2, nullptr, &n, nullptr), GMARK_TREE_OK);
    a = n;
    o.root = n;
  });
  const GLAY_StyledTree * t = p.t();
  EXPECT_EQ(t->root(t->user), a);
  EXPECT_EQ(t->parent(t->user, a), nullptr) << "the root has no parent here, although it has one in the document";
  EXPECT_EQ(t->next_sibling(t->user, a), nullptr) << "nor siblings: #t follows it in the document";
  const std::vector<std::string> want = {"<div>", " 'x'", " 'y'", " <span>", "  'z'"};
  EXPECT_EQ(walk(t), want);
}

TEST(MarkupTree, StylesAreMarkupsComputedStyles) {
  Page p;
  EXPECT_EQ(glay_unit_cmp(width_of(p, p.el("#a"), GLAY_PSEUDO_NONE), px(120)), 0);
  EXPECT_EQ(glay_unit_cmp(width_of(p, p.el("#a"), GLAY_PSEUDO_BEFORE), px(7)), 0);
  EXPECT_EQ(glay_unit_cmp(width_of(p, p.el("#b"), GLAY_PSEUDO_NONE, "margin-left"), px(5)), 0);
  EXPECT_EQ(glay_unit_cmp(width_of(p, p.el("#t"), GLAY_PSEUDO_NONE, "width", 200), px(100)), 0) << "50% of 200";
  // Every pseudo-element kind is one markup knows.
  const GLAY_StyledTree * t = p.t();
  for (int k = GLAY_PSEUDO_NONE; k <= GLAY_PSEUDO_FIRST_LINE; ++k) {
    GMARK_CSS_Computed_Style * s = nullptr;
    uint64_t v = 0;
    EXPECT_EQ(t->style(t->user, p.el("#a"), static_cast<GLAY_Pseudo>(k), &s, &v, nullptr), GLAY_OK) << k;
    EXPECT_EQ(s != nullptr, v != 0) << k;
    // markup computes a style for every pseudo-element of a rendered element; the adapter withholds ::backdrop
    // (NoElementOriginatesABackdrop), and those that are nothing with no declaration (APseudoElementNothingDeclaresForHasNoStyle).
    EXPECT_EQ(s != nullptr, k != GLAY_PSEUDO_BACKDROP && k != GLAY_PSEUDO_AFTER && k != GLAY_PSEUDO_FIRST_LETTER &&
        k != GLAY_PSEUDO_FIRST_LINE) << k;
    gmark_css_computed_free(s);
  }
  // The nested ones are markup's chains `::before::marker` and `::after::marker`, styled as a single pseudo-element is
  // whether or not its box is generated (layout asks for one only of a list item ::before or ::after).
  for (int k : {GLAY_PSEUDO_BEFORE_MARKER, GLAY_PSEUDO_AFTER_MARKER}) {
    GMARK_CSS_Computed_Style * s = nullptr;
    uint64_t v = 0;
    EXPECT_EQ(t->style(t->user, p.el("#a"), static_cast<GLAY_Pseudo>(k), &s, &v, nullptr), GLAY_OK) << k;
    EXPECT_NE(s, nullptr) << k;
    EXPECT_NE(v, 0u) << k;
    gmark_css_computed_free(s);
  }
}

// A ::before, ::after, ::first-line or ::first-letter that nothing declares for has no style, and has one as soon as
// something does.
TEST(MarkupTree, APseudoElementNothingDeclaresForHasNoStyle) {
  Page p("<!DOCTYPE html><html><head><style>.d::before,.d::after,.d::first-line,.d::first-letter{color:red}</style></head>"
      "<body><div id=b>x</div></body></html>");
  GMARK_Tree_Node * b = p.el("#b");
  const GLAY_StyledTree * t = p.t();
  const auto styled = [&](GLAY_Pseudo k) {
    GMARK_CSS_Computed_Style * s = nullptr;
    uint64_t v = 77;
    EXPECT_EQ(t->style(t->user, b, k, &s, &v, nullptr), GLAY_OK) << k;
    EXPECT_EQ(s != nullptr, v != 0) << k;
    gmark_css_computed_free(s);
    return s != nullptr;
  };
  const GLAY_Pseudo four[] = {GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER, GLAY_PSEUDO_FIRST_LINE, GLAY_PSEUDO_FIRST_LETTER};
  for (GLAY_Pseudo k : four) {
    EXPECT_FALSE(styled(k)) << k;
  }
  EXPECT_TRUE(styled(GLAY_PSEUDO_MARKER)) << "a marker is made whatever is declared";
  ASSERT_EQ(gmark_tree_element_set_attribute(b, nullptr, nullptr, "class", "d", 1), GMARK_TREE_OK);
  p.sync();
  for (GLAY_Pseudo k : four) {
    EXPECT_TRUE(styled(k)) << k;
  }
  ASSERT_EQ(gmark_tree_element_set_attribute(b, nullptr, nullptr, "class", "", 0), GMARK_TREE_OK);
  p.sync();
  for (GLAY_Pseudo k : four) {
    EXPECT_FALSE(styled(k)) << k;
  }
}

TEST(MarkupTree, AStyleVersionMovesExactlyWithItsValue) {
  Page p;
  GMARK_Tree_Node * a = p.el("#a");
  GMARK_Tree_Node * b = p.el("#b");
  const uint64_t va = version_of(p, a);
  const uint64_t vb = version_of(p, b);
  const uint64_t vbefore = version_of(p, a, GLAY_PSEUDO_BEFORE);
  EXPECT_NE(va, 0u);
  EXPECT_EQ(version_of(p, a), va) << "a second read of an unchanged style";
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "wide", 4), GMARK_TREE_OK);
  p.sync();
  const uint64_t va2 = version_of(p, a);
  EXPECT_NE(va2, va) << "#a.wide changes #a's width";
  EXPECT_EQ(glay_unit_cmp(width_of(p, a, GLAY_PSEUDO_NONE), px(300)), 0);
  EXPECT_EQ(version_of(p, b), vb) << "#b inherits nothing that changed";
  EXPECT_EQ(version_of(p, a, GLAY_PSEUDO_BEFORE), vbefore) << "#a::before's value did not change";
  // An attribute that no rule reads leaves the value alone.
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "data-x", "1", 1), GMARK_TREE_OK);
  p.sync();
  EXPECT_EQ(version_of(p, a), va2);
}

TEST(MarkupTree, AStyleIsAskedOfARenderedElement) {
  Page p;
  const GLAY_StyledTree * t = p.t();
  GMARK_CSS_Computed_Style * s = nullptr;
  uint64_t v = 0;
  GLAY_Error e{};
  p.unrendered.insert(gmark_css_markup_handle(p.el("#t")));
  gmark_cssom_document_tree_changed(p.doc);
  EXPECT_EQ(t->style(t->user, p.el("#t"), GLAY_PSEUDO_NONE, &s, &v, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "element_state");
  EXPECT_EQ(s, nullptr);
  // A text node, an out-of-range kind and missing outputs.
  GLAY_Node text = t->first_child(t->user, p.el("#a"));
  e = GLAY_Error{};
  EXPECT_EQ(t->style(t->user, text, GLAY_PSEUDO_NONE, &s, &v, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "node");
  e = GLAY_Error{};
  EXPECT_EQ(t->style(t->user, p.el("#a"), static_cast<GLAY_Pseudo>(GLAY_PSEUDO_LAST + 1), &s, &v, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "pseudo");
  EXPECT_EQ(t->style(t->user, p.el("#a"), static_cast<GLAY_Pseudo>(-1), &s, &v, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(t->style(t->user, p.el("#a"), GLAY_PSEUDO_NONE, nullptr, &v, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(t->style(t->user, p.el("#a"), GLAY_PSEUDO_NONE, &s, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_markup_tree_last_status(p.adapter), GMARK_CSS_OK) << "none of these reached markup";
}

// The pseudo-elements of columns and of footnotes are styled by their selectors; a page's boxes are no element's, and
// asking for one must not give the element's own style.
TEST(MarkupTree, ColumnsAreStyledAndPageBoxesAreNoElements) {
  Page p("<!doctype html><style>#c::column{letter-spacing:3px}#c::column::scroll-marker{letter-spacing:4px}"
         "#d::details-content::column{letter-spacing:5px}#c::footnote-call{letter-spacing:6px}#c::footnote-marker{letter-spacing:7px}#c,#d{letter-spacing:9px}</style><div id=c></div><details id=d></details>");
  const GLAY_StyledTree * t = p.t();
  auto spacing = [&](const char * id, GLAY_Pseudo pseudo) {
    GMARK_CSS_Computed_Style * s = nullptr;
    uint64_t v = 0;
    GLAY_Error e{};
    EXPECT_EQ(t->style(t->user, p.el(id), pseudo, &s, &v, &e), GLAY_OK) << id << " " << pseudo << ": " << (e.message ? e.message : "");
    EXPECT_EQ(s == nullptr, v == 0);
    int got = s ? static_cast<int>(px_of(s, "letter-spacing")) : -1;
    gmark_css_computed_free(s);
    return got;
  };
  EXPECT_EQ(spacing("#c", GLAY_PSEUDO_COLUMN), 3);
  EXPECT_EQ(spacing("#c", GLAY_PSEUDO_COLUMN_SCROLL_MARKER), 4);
  EXPECT_EQ(spacing("#d", GLAY_PSEUDO_DETAILS_CONTENT_COLUMN), 5);
  EXPECT_EQ(spacing("#c", GLAY_PSEUDO_FOOTNOTE_CALL), 6);
  EXPECT_EQ(spacing("#c", GLAY_PSEUDO_FOOTNOTE_MARKER), 7);
  EXPECT_EQ(spacing("#c", GLAY_PSEUDO_DETAILS_CONTENT_COLUMN), -1) << "only a details has the slot";
  GMARK_CSS_Computed_Style * own = nullptr;
  uint64_t v = 0;
  ASSERT_EQ(t->style(t->user, p.el("#c"), GLAY_PSEUDO_NONE, &own, &v, nullptr), GLAY_OK);
  for (int i = GLAY_PSEUDO_PAGE; i <= GLAY_PSEUDO_LAST; i++) {
    EXPECT_EQ(spacing("#c", static_cast<GLAY_Pseudo>(i)), -1) << i;
    GMARK_CSS_Computed_Style * s = nullptr;
    v = 1;
    EXPECT_EQ(t->style_with_parents(t->user, p.el("#c"), static_cast<GLAY_Pseudo>(i), own, nullptr, &s, &v, nullptr), GLAY_OK);
    EXPECT_EQ(s, nullptr) << i;
    EXPECT_EQ(v, 0u) << i;
    s = nullptr;
    EXPECT_EQ(t->position_option_style(t->user, p.el("#c"), static_cast<GLAY_Pseudo>(i), 0, nullptr, &s, nullptr), GLAY_OK) << i;
    EXPECT_EQ(s, nullptr) << i;
  }
  gmark_css_computed_free(own);
}

// Spans as "Forming a table" reads them; MathML's cell has its own name for the first, and nothing else spans.
TEST(MarkupTree, SpansAreReadFromTheAttributesOfTableParts) {
  Page p("<!doctype html><table><colgroup id=g span=3><col id=c0 span=0><col id=c1 span=2000></colgroup><tr>"
         "<td id=a colspan=2 rowspan=3><td id=b colspan=0 rowspan=0><td id=c colspan=1001 rowspan=70000><td id=d colspan=x rowspan=-1>"
         "<th id=e colspan=' +4z' rowspan=99999999999999></table><div id=v colspan=5 rowspan=5 span=5></div>"
         "<math><mtable><mtr><mtd id=m columnspan=4 rowspan=0></mtd><mtd id=n colspan=6></mtd></mtr></mtable></math>");
  const GLAY_StyledTree * t = p.t();
  auto spans = [&](const char * id) {
    uint32_t columns = 77, rows = 77;
    EXPECT_EQ(t->cell_spans(t->user, p.el(id), &columns, &rows, nullptr), GLAY_OK) << id;
    return std::to_string(columns) + "x" + std::to_string(rows);
  };
  EXPECT_EQ(spans("#a"), "2x3");
  EXPECT_EQ(spans("#b"), "1x0") << "a rowspan of 0 is every row to the end of the group";
  EXPECT_EQ(spans("#c"), "1000x65534");
  EXPECT_EQ(spans("#d"), "1x1");
  EXPECT_EQ(spans("#e"), "4x65534");
  EXPECT_EQ(spans("#g"), "3x1");
  EXPECT_EQ(spans("#c0"), "1x1");
  EXPECT_EQ(spans("#c1"), "1000x1");
  EXPECT_EQ(spans("#v"), "1x1");
  EXPECT_EQ(spans("#m"), "4x0");
  EXPECT_EQ(spans("#n"), "1x1");
  uint32_t c = 0, r = 0;
  GLAY_Error e{};
  EXPECT_EQ(t->cell_spans(t->user, gmark_tree_document_root(p.markup), &c, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "node");
}

// MathML Core, "Types for MathML Attributes in the HTML Namespace": a <length-percentage> as CSS Values 4 has it, "em" and
// the like being of the element's own font.
TEST(MarkupTree, MathMLAttributesAreReadAsWrittenAndAsLengths) {
  Page p("<style>html{font-size:8px}*{--x:1px}</style><div style='font-size:10px'><math style='font-size:20px'>"
         "<mo id=o form='  Prefix ' minsize='' em=2em ex=1ex rem=1rem px=' -3.5px ' calc='calc(1em + 50%)' calc1='calc(10px)' calc2='calc(10%)' min='min(1px, 2px)' comment='1em/*(*/' percent=150% zero=0"
         " number=2 word=thin wide=inherit var='var(--x,1px)' junk='1px 2px' in=1in angle=1deg>(</mo>"
         "<mo id=z style='zoom:2' px=3px em=1em>)</mo></math></div>");
  const GLAY_StyledTree * t = p.t();
  auto written = [&](const char * id, const char * name) {
    const char * v = nullptr;
    size_t n = 7;
    EXPECT_EQ(t->math_attribute(t->user, p.el(id), name, &v, &n, nullptr), GLAY_OK);
    EXPECT_TRUE(v || n == 0);
    return v ? "'" + std::string(v, n) + "'" : "none";
  };
  EXPECT_EQ(written("#o", "form"), "'  Prefix '");
  EXPECT_EQ(written("#o", "minsize"), "''");
  EXPECT_EQ(written("#o", "maxsize"), "none");
  EXPECT_EQ(written("#z", "form"), "none");
  auto length = [&](const char * id, const char * name, double basis) -> std::string {
    GMARK_CSS_Computed_Style * style = nullptr;
    uint64_t version = 0;
    EXPECT_EQ(t->style(t->user, p.el(id), GLAY_PSEUDO_NONE, &style, &version, nullptr), GLAY_OK);
    GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
    GLAY_Unit out = glay_unit_zero(), of = glay_unit_from_raw(static_cast<int64_t>(basis * 64), nullptr);
    bool clamped = false;
    GLAY_Error e{};
    EXPECT_EQ(t->math_length(t->user, p.el(id), name, style, basis < 0 ? nullptr : &of, &kind, &out, &clamped, &e), GLAY_OK)
        << name << ": " << (e.message ? e.message : "");
    EXPECT_FALSE(clamped);
    gmark_css_computed_free(style);
    if (kind != GLAY_LENGTH_RESOLVED) {
      return kind == GLAY_LENGTH_NOT_LENGTH ? "no" : "percent";
    }
    char text[40];
    std::snprintf(text, sizeof text, "%g", static_cast<double>(glay_unit_to_raw(out)) / 64);
    return text;
  };
  EXPECT_EQ(length("#o", "em", -1), "40");
  EXPECT_EQ(length("#o", "ex", -1), "10") << "half an em, where the environment has no font metrics";
  EXPECT_EQ(length("#o", "rem", -1), "8");
  EXPECT_EQ(length("#o", "px", -1), "-3.5");
  EXPECT_EQ(length("#o", "in", -1), "96");
  EXPECT_EQ(length("#o", "zero", -1), "0");
  EXPECT_EQ(length("#o", "comment", -1), "20");
  EXPECT_EQ(length("#o", "percent", 100), "150");
  EXPECT_EQ(length("#o", "percent", -1), "percent");
  for (const char * name : {"number", "word", "wide", "var", "junk", "angle", "minsize", "maxsize", "calc", "calc1", "calc2", "min"}) {
    EXPECT_EQ(length("#o", name, 100), "no") << name;
  }
  EXPECT_EQ(length("#z", "px", -1), "6") << "with the element's zoom, as its other lengths";
  EXPECT_EQ(length("#z", "em", -1), "40");
  const GLAY_Node document = gmark_tree_document_root(p.markup);
  const char * v = nullptr;
  size_t n = 0;
  GLAY_Error e{};
  EXPECT_EQ(t->math_attribute(t->user, document, "form", &v, &n, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "node");
  GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
  GLAY_Unit out = glay_unit_zero();
  EXPECT_EQ(t->math_length(t->user, document, "px", nullptr, nullptr, &kind, &out, nullptr, &e), GLAY_ERR_INVALID);
}

// The two callbacks give an operator's algorithms (embellish_internal.h) all they read of its attributes.
TEST(MarkupTree, AnOperatorsPropertiesComeFromItsAttributes) {
  Page p("<math style='font-size:20px'><mo id=o form=prefix stretchy=false lspace=1em rspace=50% minsize='200%'"
         " maxsize=3em>+</mo><mo id=q lspace=thick maxsize=inherit>+</mo></math>");
  struct Core {
    const GLAY_StyledTree * t;
    GLAY_Node node;
    GMARK_CSS_Computed_Style * style;
  };
  static const char * const names[] = {
      "form", "stretchy", "symmetric", "largeop", "movablelimits", "lspace", "rspace", "minsize", "maxsize"};
  GLAY_MathOperatorSource source{};
  source.text = [](void *, const void *, const char ** text, size_t * length, GLAY_Error *) {
    *text = "+";
    *length = 1;
    return GLAY_OK;
  };
  source.attribute = [](void *, const void * core, GLAY_MathOperatorAttribute a, size_t * length) {
    const Core * c = static_cast<const Core *>(core);
    const char * v = nullptr;
    EXPECT_EQ(c->t->math_attribute(c->t->user, c->node, names[a], &v, length, nullptr), GLAY_OK);
    return v;
  };
  source.length = [](void *, const void * core, GLAY_MathOperatorAttribute a, GLAY_Unit basis, bool * given, GLAY_Unit * out,
                      bool * clamped, GLAY_Error * error) {
    const Core * c = static_cast<const Core *>(core);
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    GLAY_Result r = c->t->math_length(c->t->user, c->node, names[a], c->style, &basis, &kind, out, clamped, error);
    *given = kind == GLAY_LENGTH_RESOLVED;
    return r;
  };
  source.em = [](void *, const void *) { return glay_unit_from_raw(20 * 64, nullptr); };
  auto read = [&](const char * id, GLAY_MathOperatorProperties & o, GLAY_MathOperatorSizes & z) {
    const GLAY_StyledTree * t = p.t();
    Core core{t, p.el(id), nullptr};
    uint64_t version = 0;
    bool clamped = false;
    EXPECT_EQ(t->style(t->user, core.node, GLAY_PSEUDO_NONE, &core.style, &version, nullptr), GLAY_OK);
    GLAY_MathEmbellishment record{};
    record.core = &core;
    record.placed = GLAY_MATH_FORM_INFIX;
    EXPECT_EQ(glay__math_operator_properties(&source, &record, &o, &clamped, nullptr), GLAY_OK);
    EXPECT_EQ(glay__math_operator_sizes(&source, &record, glay_unit_from_raw(10 * 64, nullptr), &z, &clamped, nullptr), GLAY_OK);
    gmark_css_computed_free(core.style);
  };
  GLAY_MathOperatorProperties o{}, q{};
  GLAY_MathOperatorSizes z{}, y{};
  read("#o", o, z);
  read("#q", q, y);
  EXPECT_EQ(o.form, GLAY_MATH_FORM_PREFIX);
  EXPECT_FALSE(o.stretchy);
  EXPECT_EQ(glay_unit_to_raw(o.lspace), 20 * 64);
  EXPECT_EQ(glay_unit_to_raw(o.rspace), 0) << "half of the dictionary's 0 for a prefix plus";
  EXPECT_EQ(glay_unit_to_raw(z.minsize), 20 * 64);
  EXPECT_TRUE(z.bounded);
  EXPECT_EQ(glay_unit_to_raw(z.maxsize), 60 * 64);
  EXPECT_EQ(q.form, GLAY_MATH_FORM_INFIX);
  EXPECT_NEAR(static_cast<double>(glay_unit_to_raw(q.lspace)) / 64, 20 * 4.0 / 18, 1.0 / 64) << "the dictionary's";
  EXPECT_EQ(glay_unit_to_raw(y.minsize), 10 * 64);
  EXPECT_FALSE(y.bounded);
}

// "Frames and framesets": the attributes of a frameset, and the borders and colors frames take from those around them.
TEST(MarkupTree, FramesHaveTheirAttributes) {
  Page p("<!doctype html><frameset id=o cols='20%,*' border=4 bordercolor=red><frame id=f><frameset id=i rows='1,2' frameborder=no>"
         "<frame id=g><frame id=h frameborder=1 bordercolor=''></frameset></frameset>");
  const GLAY_StyledTree * t = p.t();
  auto of = [&](const char * id) {
    GLAY_HtmlRendering h{};
    h.size = sizeof h;
    EXPECT_EQ(t->html_rendering(t->user, p.el(id), &h, nullptr), GLAY_OK) << id;
    return h;
  };
  GLAY_HtmlRendering o = of("#o"), f = of("#f"), i = of("#i"), g = of("#g"), h = of("#h"), root = of("html");
  EXPECT_EQ(std::string(o.frameset_columns, o.frameset_columns_length), "20%,*");
  EXPECT_EQ(o.frameset_rows, nullptr);
  EXPECT_EQ(o.frameset_border_width, 4);
  EXPECT_TRUE(o.frame_border);
  EXPECT_EQ(std::string(i.frameset_rows, i.frameset_rows_length), "1,2");
  EXPECT_EQ(i.frameset_border_width, -1);
  EXPECT_FALSE(i.frame_border);
  EXPECT_TRUE(f.frame_border);
  EXPECT_EQ(f.frameset_border_width, -1);
  EXPECT_FALSE(g.frame_border) << "from the frameset around it";
  EXPECT_TRUE(h.frame_border);
  for (const GLAY_HtmlRendering * x : {&o, &f, &i, &g, &h}) {
    EXPECT_EQ(x->frame_border_color[0], 255) << "the outer frameset's, through every frame that has none";
    EXPECT_EQ(x->frame_border_color[1], 0);
  }
  EXPECT_FALSE(root.frame_border);
  EXPECT_EQ(root.frameset_border_width, -1);
  // A `border` that is there is a width whatever it says; only none at all leaves it to the frameset around.
  const struct {
    const char * value;
    int32_t width;
  } borders[] = {{"0", 0}, {"7.9", 7}, {"10px", 10}, {"", 0}, {"abc", 0}, {"-3", 1}, {"99999999999", INT32_MAX}};
  for (const auto & b : borders) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#i"), nullptr, nullptr, "border", b.value, std::strlen(b.value)), GMARK_TREE_OK);
    EXPECT_EQ(of("#i").frameset_border_width, b.width) << b.value;
  }
  // `frameborder`: of a frame a word that begins with "y", or a number other than 0; of a frameset four words, and any other
  // says nothing: #i is in a frameset with borders.
  const struct {
    const char * value;
    bool frame, frameset;
  } words[] = {{"", false, true}, {"x", false, true}, {"off", false, true}, {"2", true, true}, {"-1", true, true}, {"1x", true, true},
      {"y", true, true}, {"Yellow", true, true}, {"0", false, false}, {"no", false, false}, {"NO", false, false}, {"0x", false, true}};
  for (const auto & w : words) {
    for (const char * id : {"#h", "#i"}) {
      ASSERT_EQ(gmark_tree_element_set_attribute(p.el(id), nullptr, nullptr, "frameborder", w.value, std::strlen(w.value)), GMARK_TREE_OK);
    }
    EXPECT_EQ(of("#h").frame_border, w.frame) << w.value;
    EXPECT_EQ(of("#i").frame_border, w.frameset) << w.value;
  }
}

// The states of an `input` whose `display` is not held to a block's, in any letter case.
TEST(MarkupTree, InputsHaveTheirKind) {
  Page p("<input id=c type=checkbox><input id=r type=Radio><input id=i type=image><input id=t type=text><input id=n>"
         "<button id=b type=radio></button>");
  const GLAY_StyledTree * t = p.t();
  const std::pair<const char *, GLAY_HtmlInput> want[] = {{"#c", GLAY_HTML_INPUT_CHECKABLE}, {"#r", GLAY_HTML_INPUT_CHECKABLE},
      {"#i", GLAY_HTML_INPUT_IMAGE_BUTTON}, {"#t", GLAY_HTML_INPUT_OTHER}, {"#n", GLAY_HTML_INPUT_OTHER}, {"#b", GLAY_HTML_INPUT_OTHER}};
  for (const auto & [id, kind] : want) {
    GLAY_HtmlRendering h{};
    h.size = sizeof h;
    EXPECT_EQ(t->html_rendering(t->user, p.el(id), &h, nullptr), GLAY_OK) << id;
    EXPECT_EQ(h.input, kind) << id;
  }
}

// The alpha of an image is the caller's, and without one the table has no such callback.
TEST(MarkupTree, TheAlphaOfAnImageIsTheCallers) {
  static const uint8_t pixels[6] = {0, 255, 9, 128, 0, 9};
  Page none;
  EXPECT_FALSE(glay_styled_tree_has(none.t(), GLAY_STYLED_CB_IMAGE_ALPHA));
  int calls = 0;
  Page p(kPage, [&](GLAY_MarkupTreeOptions & o) {
    o.image_alpha_user = &calls;
    o.image_alpha = [](void * user, const GMARK_Tree_Node *, GLAY_Pseudo, const GMARK_CSS_Value *, uint32_t width, uint32_t height,
                        const uint8_t ** alpha, size_t * stride, bool *, GLAY_Error *) {
      ++*static_cast<int *>(user);
      EXPECT_EQ(width * height, 4u);
      *alpha = pixels;
      *stride = 3;
      return GLAY_OK;
    };
  });
  const GLAY_StyledTree * t = p.t();
  const uint8_t * alpha = nullptr;
  size_t stride = 0;
  bool valid = true;
  ASSERT_EQ(t->image_alpha(t->user, p.el("#a"), GLAY_PSEUDO_NONE, nullptr, 2, 2, &alpha, &stride, &valid, nullptr), GLAY_OK);
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(alpha[stride], 128);
  EXPECT_EQ(t->image_alpha(t->user, t->first_child(t->user, p.el("#a")), GLAY_PSEUDO_NONE, nullptr, 2, 2, &alpha, &stride, &valid,
      nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(calls, 1);
}

// A details' shadow boxes: its ::details-content as the selector styles it, its default summary and that summary's
// marker as markup styles them apart from any selector, each with a version that moves with `open`; none of them on an
// element that is no details. The slot's own pseudo-elements are its selector's (`::details-content::before`); the
// default summary made from parents is markup's too.
TEST(MarkupTree, ADetailsHasItsShadowBoxes) {
  Page p("<!doctype html><style>#y{letter-spacing:6px}</style><details id=d><div id=k></div></details><div id=x></div>"
         "<div id=y></div>");
  // The HTML Standard's sheet, whose rules for the shadow tree hide a closed details' contents.
  ASSERT_EQ(gmark_cssom_document_register_html_ua_sheet(p.doc, GMARK_CSS_HTML_UA_STANDARD, nullptr, nullptr), GMARK_CSS_OK);
  p.sync();
  const GLAY_StyledTree * t = p.t();
  GLAY_Node d = p.el("#d"), x = p.el("#x");
  uint64_t closed[3] = {0, 0, 0};
  const GLAY_Pseudo kinds[3] = {GLAY_PSEUDO_DETAILS_CONTENT, GLAY_PSEUDO_DEFAULT_SUMMARY, GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER};
  for (int i = 0; i < 3; i++) {
    GMARK_CSS_Computed_Style * s = nullptr;
    GLAY_Error e{};
    ASSERT_EQ(t->style(t->user, d, kinds[i], &s, &closed[i], &e), GLAY_OK) << (e.message ? e.message : "");
    EXPECT_NE(s, nullptr) << i;
    EXPECT_NE(closed[i], 0u) << i;
    gmark_css_computed_free(s);
    s = nullptr;
    uint64_t v = 7;
    ASSERT_EQ(t->style(t->user, x, kinds[i], &s, &v, &e), GLAY_OK);
    EXPECT_EQ(s, nullptr) << i;
    EXPECT_EQ(v, 0u) << i;
  }
  EXPECT_NE(closed[1], closed[2]) << "the marker's version is its own";
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#d"), nullptr, nullptr, "open", "", 0), GMARK_TREE_OK);
  p.sync();
  for (int i = 0; i < 3; i++) {
    GMARK_CSS_Computed_Style * s = nullptr;
    uint64_t v = 0;
    ASSERT_EQ(t->style(t->user, d, kinds[i], &s, &v, nullptr), GLAY_OK);
    EXPECT_NE(v, closed[i]) << i << ": opening it is a change of the box's style";
    gmark_css_computed_free(s);
  }
  // Made from parents: a ::details-content is; a default summary is not, and its style is not asked that way.
  GMARK_CSS_Computed_Style * parent = nullptr, * s = nullptr;
  uint64_t v = 0;
  GLAY_Error e{};
  ASSERT_EQ(t->style(t->user, d, GLAY_PSEUDO_NONE, &parent, &v, nullptr), GLAY_OK);
  EXPECT_EQ(t->style_with_parents(t->user, d, GLAY_PSEUDO_DETAILS_CONTENT, nullptr, parent, &s, &v, nullptr), GLAY_OK);
  EXPECT_NE(s, nullptr);
  gmark_css_computed_free(s);
  s = nullptr;
  EXPECT_EQ(t->style_with_parents(t->user, x, GLAY_PSEUDO_DETAILS_CONTENT, nullptr, parent, &s, &v, nullptr), GLAY_OK);
  EXPECT_EQ(s, nullptr);
  // A default summary from parents: what it inherits it takes from the parent given for the details, and its ::marker
  // from the one given for the summary.
  {
    GMARK_CSS_Computed_Style * spaced = nullptr;
    ASSERT_EQ(t->style(t->user, p.el("#y"), GLAY_PSEUDO_NONE, &spaced, &v, nullptr), GLAY_OK);
    EXPECT_EQ(px_of(spaced, "letter-spacing"), 6);
    for (GLAY_Pseudo k : {GLAY_PSEUDO_DEFAULT_SUMMARY, GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER}) {
      ASSERT_EQ(t->style(t->user, d, k, &s, &v, &e), GLAY_OK);
      ASSERT_NE(s, nullptr) << k;
      EXPECT_NE(px_of(s, "letter-spacing"), 6) << k << ": without parents, from the details";
      gmark_css_computed_free(s);
      s = nullptr;
      ASSERT_EQ(t->style_with_parents(t->user, d, k, spaced, nullptr, &s, &v, &e), GLAY_OK) << (e.message ? e.message : "");
      ASSERT_NE(s, nullptr) << k;
      EXPECT_NE(v, 0u) << k;
      EXPECT_EQ(px_of(s, "letter-spacing"), 6) << k;
      gmark_css_computed_free(s);
      s = nullptr;
      ASSERT_EQ(t->style_with_parents(t->user, x, k, spaced, nullptr, &s, &v, &e), GLAY_OK);
      EXPECT_EQ(s, nullptr) << k << ": only a details has one";
    }
    gmark_css_computed_free(spaced);
  }
  gmark_css_computed_free(parent);
}

// The pseudo-elements of a details' slot (CSS Pseudo 4, 9.4: an element-backed pseudo-element takes those an element
// does) are styled by their selectors, from the slot's style; an element that is no details has none.
TEST(MarkupTree, TheSlotsPseudoElementsAreItsSelectors) {
  Page p("<!doctype html><style>#d::details-content{display:list-item;letter-spacing:3px}"
         " #d::details-content::before{content:'b';display:list-item;letter-spacing:8px}"
         " #d::details-content::after{content:'a';display:list-item;letter-spacing:7px}"
         " #d::details-content::first-line{letter-spacing:4px} #d::details-content::first-letter{letter-spacing:5px}</style>"
         "<details open id=d><div id=k></div></details><div id=x></div>");
  const GLAY_StyledTree * t = p.t();
  struct K {
    GLAY_Pseudo pseudo;
    double spacing;
  } kinds[] = {
      {GLAY_PSEUDO_DETAILS_CONTENT_BEFORE, 8},
      {GLAY_PSEUDO_DETAILS_CONTENT_AFTER, 7},
      {GLAY_PSEUDO_DETAILS_CONTENT_MARKER, 3},
      {GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER, 8},
      {GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER, 7},
      {GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE, 4},
      {GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER, 5},
  };
  for (const K & k : kinds) {
    GMARK_CSS_Computed_Style * s = nullptr;
    uint64_t v = 0;
    GLAY_Error e{};
    ASSERT_EQ(t->style(t->user, p.el("#d"), k.pseudo, &s, &v, &e), GLAY_OK) << (e.message ? e.message : "");
    ASSERT_NE(s, nullptr) << k.pseudo;
    EXPECT_NE(v, 0u) << k.pseudo;
    EXPECT_EQ(px_of(s, "letter-spacing"), k.spacing) << k.pseudo;
    gmark_css_computed_free(s);
    s = nullptr;
    v = 7;
    ASSERT_EQ(t->style(t->user, p.el("#x"), k.pseudo, &s, &v, &e), GLAY_OK);
    EXPECT_EQ(s, nullptr) << k.pseudo;
    EXPECT_EQ(v, 0u) << k.pseudo;
    ASSERT_EQ(t->style_with_parents(t->user, p.el("#x"), k.pseudo, nullptr, nullptr, &s, &v, &e), GLAY_OK);
    EXPECT_EQ(s, nullptr) << k.pseudo;
  }
}

TEST(MarkupTree, MarkupsFailureKeepsItsStatus) {
  // A CSSOM document with no element interface cannot compute a style.
  Page p(kPage, nullptr, false);
  const GLAY_StyledTree * t = p.t();
  GMARK_CSS_Computed_Style * s = nullptr;
  uint64_t v = 0;
  GLAY_Error e{};
  EXPECT_EQ(t->style(t->user, p.el("#a"), GLAY_PSEUDO_NONE, &s, &v, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "markup");
  EXPECT_EQ(glay_markup_tree_last_status(p.adapter), GMARK_CSS_E_UNSUPPORTED);
}

TEST(MarkupTree, TextAndItsVersion) {
  Page p;
  const GLAY_StyledTree * t = p.t();
  GMARK_Tree_Node * x = gmark_tree_node_first_child(p.el("#a"));
  const char * s = nullptr;
  size_t len = 0;
  uint64_t v1 = 0;
  ASSERT_EQ(t->text(t->user, x, &s, &len, &v1, nullptr), GLAY_OK);
  EXPECT_EQ(std::string(s, len), "x");
  uint64_t again = 0;
  ASSERT_EQ(t->text(t->user, x, &s, &len, &again, nullptr), GLAY_OK);
  EXPECT_EQ(again, v1);
  ASSERT_EQ(gmark_tree_node_set_data(x, "xyz", 3), GMARK_TREE_OK);
  uint64_t v2 = 0;
  ASSERT_EQ(t->text(t->user, x, &s, &len, &v2, nullptr), GLAY_OK);
  EXPECT_EQ(std::string(s, len), "xyz");
  EXPECT_NE(v2, v1) << "a text's version moves when its text does";
  // And only then: another node's text, moving this node and an attribute leave it where it is, though each moves
  // the document's generation.
  uint64_t gen = gmark_tree_document_generation(p.markup);
  GMARK_Tree_Node * z = gmark_tree_node_first_child(p.el("#b"));
  ASSERT_EQ(gmark_tree_node_set_data(z, "zz", 2), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(p.el("#t"), x), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "title", "t", 1), GMARK_TREE_OK);
  EXPECT_NE(gmark_tree_document_generation(p.markup), gen);
  uint64_t v3 = 0;
  ASSERT_EQ(t->text(t->user, x, &s, &len, &v3, nullptr), GLAY_OK);
  EXPECT_EQ(v3, v2) << "a text's version moves with its own text and nothing else";
  GLAY_Error e{};
  EXPECT_EQ(t->text(t->user, p.el("#a"), &s, &len, &v2, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "node");
  EXPECT_EQ(t->text(t->user, x, nullptr, &len, &v2, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(t->text(t->user, x, &s, nullptr, &v2, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(t->text(t->user, x, &s, &len, nullptr, nullptr), GLAY_ERR_INVALID);
}

TEST(MarkupTree, CdataIsTextAndAnEntityReferenceIsRefusedByName) {
  Page p;
  const GLAY_StyledTree * t = p.t();
  GMARK_Tree_Node * a = p.el("#a");
  GMARK_Tree_Node * cdata = nullptr;
  GMARK_Tree_Node * ref = nullptr;
  ASSERT_EQ(gmark_tree_create_cdata(p.markup, "<c>", 3, &cdata), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(a, cdata), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_create_entity_reference(p.markup, "ext", 3, &ref), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(a, ref), GMARK_TREE_OK);
  GLAY_Node last = nullptr;
  GLAY_Node before_last = nullptr;
  for (GLAY_Node c = t->first_child(t->user, a); c; c = t->next_sibling(t->user, c)) {
    before_last = last;
    last = c;
  }
  ASSERT_EQ(before_last, cdata);
  ASSERT_EQ(last, ref);
  EXPECT_EQ(t->kind(t->user, cdata), GLAY_NODE_TEXT);
  EXPECT_EQ(t->kind(t->user, ref), GLAY_NODE_TEXT);
  const char * s = nullptr;
  size_t len = 0;
  uint64_t v = 0;
  ASSERT_EQ(t->text(t->user, cdata, &s, &len, &v, nullptr), GLAY_OK);
  EXPECT_EQ(std::string(s, len), "<c>");
  GLAY_Error e{};
  EXPECT_EQ(t->text(t->user, ref, &s, &len, &v, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "entity-reference");
}

namespace {
struct ReplacedLog {
  const GMARK_Tree_Node * seen = nullptr;
};
GLAY_Result measure(void * user, const GMARK_Tree_Node * element, bool * is_replaced, GLAY_Replaced * out, GLAY_Error *) {
  static_cast<ReplacedLog *>(user)->seen = element;
  *is_replaced = true;
  out->has_natural_ratio = true;
  out->ratio_width = 4;
  out->ratio_height = 3;
  out->version = 9;
  return GLAY_OK;
}
} // namespace

TEST(MarkupTree, ReplacedContentIsTheCallers) {
  ReplacedLog log;
  Page p(kPage, [&](GLAY_MarkupTreeOptions & o) {
    o.replaced = measure;
    o.replaced_user = &log;
  });
  const GLAY_StyledTree * t = p.t();
  ASSERT_TRUE(glay_styled_tree_has(t, GLAY_STYLED_CB_REPLACED));
  GLAY_Replaced r;
  std::memset(&r, 0, sizeof r);
  r.size = sizeof r;
  bool is = false;
  ASSERT_EQ(t->replaced(t->user, p.el("#b"), &is, &r, nullptr), GLAY_OK);
  EXPECT_TRUE(is);
  EXPECT_EQ(log.seen, p.el("#b"));
  EXPECT_EQ(r.version, 9u);
  EXPECT_EQ(glay_replaced_check(&r, nullptr), GLAY_OK);
  GLAY_Error e{};
  log.seen = nullptr;
  EXPECT_EQ(t->replaced(t->user, t->first_child(t->user, p.el("#b")), &is, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "node");
  EXPECT_EQ(log.seen, nullptr) << "a text node never reaches the caller's callback";
}

TEST(MarkupTree, CreateRefusesEachBadOptionByName) {
  Page p;
  GLAY_MarkupTree * a = nullptr;
  GLAY_Error e{};
  GLAY_MarkupTreeOptions ok = glay_markup_tree_options_default();
  ok.document = p.doc;
  ok.tree = p.markup;
  EXPECT_EQ(glay_markup_tree_create(nullptr, &a, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_markup_tree_create(&ok, nullptr, &e), GLAY_ERR_INVALID);
  struct Case {
    const char * field;
    std::function<void(GLAY_MarkupTreeOptions &)> spoil;
  };
  GMARK_Tree_Node * text = gmark_tree_node_first_child(p.el("#a"));
  Page other;
  const std::vector<Case> cases = {
      {"size", [](GLAY_MarkupTreeOptions & o) { o.size = offsetof(GLAY_MarkupTreeOptions, allocator); }},
      {"document", [](GLAY_MarkupTreeOptions & o) { o.document = nullptr; }},
      {"tree", [](GLAY_MarkupTreeOptions & o) { o.tree = nullptr; }},
      {"root", [&](GLAY_MarkupTreeOptions & o) { o.root = text; }},
      {"root", [&](GLAY_MarkupTreeOptions & o) { o.root = other.el("#a"); }},
  };
  for (const Case & c : cases) {
    GLAY_MarkupTreeOptions o = ok;
    c.spoil(o);
    e = GLAY_Error{};
    a = nullptr;
    EXPECT_EQ(glay_markup_tree_create(&o, &a, &e), GLAY_ERR_INVALID) << c.field;
    EXPECT_STREQ(e.field, c.field);
    EXPECT_EQ(a, nullptr);
  }
  glay_markup_tree_destroy(nullptr);
}

namespace {
void * no_malloc(void *, size_t) { return nullptr; }
void * no_calloc(void *, size_t, size_t) { return nullptr; }
void * no_realloc(void *, void *, size_t) { return nullptr; }
void no_free(void *, void *) {}
} // namespace

TEST(MarkupTree, OutOfMemoryMakingTheAdapter) {
  Page p;
  GLAY_Allocator none{};
  none.malloc_fn = no_malloc;
  none.calloc_fn = no_calloc;
  none.realloc_fn = no_realloc;
  none.free_fn = no_free;
  GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
  o.document = p.doc;
  o.tree = p.markup;
  o.allocator = &none;
  GLAY_MarkupTree * a = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_markup_tree_create(&o, &a, &e), GLAY_ERR_OOM);
  EXPECT_EQ(a, nullptr);
}

// Every status markup has maps to a layout result, and every limit of markup's to GLAY_ERR_LIMIT. The mapping lists markup's
// limits by name, so a status markup adds must be classified here: the count of statuses is pinned, and moves only with a
// reading of the new one. A status whose description names a limit or a max_ field must map to a limit (the converse does
// not hold: two limits' descriptions name neither).
TEST(MarkupTree, EveryMarkupStatusMaps) {
  EXPECT_EQ(glay_result_from_markup_status(GMARK_CSS_OK), GLAY_OK);
  EXPECT_EQ(glay_result_from_markup_status(GMARK_CSS_E_INVALID), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_result_from_markup_status(GMARK_CSS_E_OOM), GLAY_ERR_OOM);
  EXPECT_EQ(glay_result_from_markup_status(GMARK_CSS_E_UNSUPPORTED), GLAY_ERR_UNSUPPORTED);
  EXPECT_EQ(glay_result_from_markup_status(GMARK_CSS_E_INTERNAL), GLAY_ERR_INTERNAL);
  EXPECT_EQ(static_cast<int>(GMARK_CSS_STATUS_COUNT), 60)
      << "markup's statuses changed: classify each new one in glay_result_from_markup_status(), then move this count";
  int limits = 0;
  for (int i = 0; i < GMARK_CSS_STATUS_COUNT; ++i) {
    const GMARK_CSS_Status st = static_cast<GMARK_CSS_Status>(i);
    std::string name = gmark_css_status_string(st);
    for (char & ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const bool says_limit = name.find("max_") != std::string::npos || name.find("limit") != std::string::npos;
    const GLAY_Result r = glay_result_from_markup_status(st);
    if (r == GLAY_ERR_LIMIT) ++limits;
    if (says_limit) {
      EXPECT_EQ(r, GLAY_ERR_LIMIT) << name;
    }
  }
  EXPECT_EQ(limits, 38) << "markup's GMARK_CSS_E_LIMIT_* statuses, every one";
  EXPECT_EQ(glay_result_from_markup_status(GMARK_CSS_STATUS_COUNT), GLAY_ERR_INTERNAL);
}


// The refusal check over the adapter's tree (refusal.h): every element in tree order, its pseudo-elements beside it,
// and nothing but what the page declares refused (the HTML user-agent sheet is not registered here).
namespace {
struct Seen {
  std::string where;
  std::string property;
};
struct Walk {
  std::vector<Seen> seen;
  const GMARK_Tree_Document * markup = nullptr;
  size_t stop_after = 0; // 0: never stop
};
const char * pseudo_name(GLAY_Pseudo p) {
  switch (p) {
  case GLAY_PSEUDO_NONE: return "";
  case GLAY_PSEUDO_BEFORE: return "::before";
  case GLAY_PSEUDO_AFTER: return "::after";
  case GLAY_PSEUDO_MARKER: return "::marker";
  case GLAY_PSEUDO_FIRST_LETTER: return "::first-letter";
  case GLAY_PSEUDO_FIRST_LINE: return "::first-line";
  case GLAY_PSEUDO_BEFORE_MARKER: return "::before::marker";
  case GLAY_PSEUDO_AFTER_MARKER: return "::after::marker";
  default: return "::other";
  }
}
bool on_refusal(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GLAY_PropertyEntry * property) {
  Walk * w = static_cast<Walk *>(user);
  const GMARK_Tree_Node * n = static_cast<const GMARK_Tree_Node *>(element);
  GMARK_Tree_Attribute a{};
  std::string id = gmark_tree_element_get_attribute(n, nullptr, "id", &a) ? std::string(a.value, a.value_length) : "?";
  w->seen.push_back({id + pseudo_name(pseudo), property->name});
  return w->stop_after == 0 || w->seen.size() < w->stop_after;
}
// Three properties refused by a table of the test's own, one of them inherited: what the check does is the same whichever they are,
// and those of the ledger become fewer.
std::vector<GLAY_PropertyEntry> own_table() {
  std::vector<GLAY_PropertyEntry> out;
  for (const char * name : {"break-inside", "float-offset", "orphans"}) {
    GLAY_PropertyEntry e{};
    e.name = name;
    e.role = GLAY_PROPERTY_LAYOUT;
    out.push_back(e);
  }
  return out;
}

const char * kRefusalPage =
    "<!DOCTYPE html><html id=h><head><style>#c{float-offset:1px} #d{float-offset:2px} #a::before{content:'x';float-offset:3px} "
    "#h{orphans:3} head,body{orphans:2} #h::first-letter{color:red} #a::first-line{float-offset:4px}</style></head>"
    "<body><div id=a><p id=b><span id=c></span></p>text<em id=d></em></div><i id=e style='float-offset:5px'></i></body></html>";
} // namespace

TEST(MarkupTree, RefusalWalkVisitsEveryElementInTreeOrder) {
  Page p(kRefusalPage);
  GLAY_RefusalCheck * check = nullptr;
  const std::vector<GLAY_PropertyEntry> table = own_table();
  ASSERT_EQ(glay__refusal_check_create(table.data(), table.size(), registry(), nullptr, &check, nullptr), GLAY_OK);
  Walk w;
  size_t count = 0;
  GLAY_Error e{};
  ASSERT_EQ(glay_refusal_check_tree(check, glay_markup_tree_interface(p.adapter), on_refusal, &w, &count, &e), GLAY_OK)
      << (e.field ? e.field : "");
  std::vector<std::string> got;
  for (const Seen & s : w.seen) got.push_back(s.where + " " + s.property);
  // The root, then its ::first-letter, which inherits its orphans (nothing declares for its ::first-line, so it has
  // none; a's are not asked: a's display is initial, so it is no block container), a's ::before, then c below b, then d
  // after the text beside b, then e after a's subtree.
  std::vector<std::string> want = {"h orphans", "h::first-letter orphans", "a::before float-offset", "c float-offset",
      "d float-offset", "e float-offset"};
  EXPECT_EQ(got, want);
  EXPECT_EQ(count, want.size());

  // Stopping: the callback's false ends the walk where it is.
  Walk first;
  first.stop_after = 2;
  ASSERT_EQ(glay_refusal_check_tree(check, glay_markup_tree_interface(p.adapter), on_refusal, &first, &count, nullptr), GLAY_OK);
  EXPECT_EQ(first.seen.size(), 2u);
  EXPECT_EQ(count, 2u);
  // NULL counts.
  ASSERT_EQ(glay_refusal_check_tree(check, glay_markup_tree_interface(p.adapter), nullptr, nullptr, &count, nullptr), GLAY_OK);
  EXPECT_EQ(count, want.size());
  glay_refusal_check_destroy(check);
}

TEST(MarkupTree, RefusalWalkStaysUnderTheRoot) {
  Page p(kRefusalPage);
  GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
  o.document = p.doc;
  o.tree = p.markup;
  o.root = p.el("#b");
  GLAY_MarkupTree * sub = nullptr;
  ASSERT_EQ(glay_markup_tree_create(&o, &sub, nullptr), GLAY_OK);
  GLAY_RefusalCheck * check = nullptr;
  const std::vector<GLAY_PropertyEntry> table = own_table();
  ASSERT_EQ(glay__refusal_check_create(table.data(), table.size(), registry(), nullptr, &check, nullptr), GLAY_OK);
  Walk w;
  ASSERT_EQ(glay_refusal_check_tree(check, glay_markup_tree_interface(sub), on_refusal, &w, nullptr, nullptr), GLAY_OK);
  std::vector<std::string> got;
  for (const Seen & s : w.seen) got.push_back(s.where + " " + s.property);
  EXPECT_EQ(got, (std::vector<std::string>{"c float-offset"}));
  glay_refusal_check_destroy(check);
  glay_markup_tree_destroy(sub);
}

TEST(MarkupTree, RefusalWalkPassesOnTheTreesFailure) {
  Page p(kRefusalPage);
  p.unrendered.insert(gmark_css_markup_handle(p.el("#d")));
  gmark_cssom_document_tree_changed(p.doc);
  GLAY_RefusalCheck * check = nullptr;
  ASSERT_EQ(glay_refusal_check_create(registry(), nullptr, &check, nullptr), GLAY_OK);
  GLAY_Error e{};
  EXPECT_EQ(glay_refusal_check_tree(check, glay_markup_tree_interface(p.adapter), nullptr, nullptr, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "element_state");
  glay_refusal_check_destroy(check);
}

// markup styles a ::backdrop of any element; only an element in the top layer has one, and the adapter knows of none.
TEST(MarkupTree, NoElementOriginatesABackdrop) {
  Page p;
  const GLAY_StyledTree * t = glay_markup_tree_interface(p.adapter);
  GMARK_CSS_Computed_Style * s = reinterpret_cast<GMARK_CSS_Computed_Style *>(1);
  uint64_t v = 7;
  EXPECT_EQ(t->style(t->user, p.el("#a"), GLAY_PSEUDO_BACKDROP, &s, &v, nullptr), GLAY_OK);
  EXPECT_EQ(s, nullptr);
  EXPECT_EQ(v, 0u);
  // markup itself does give one, which is what the adapter must not pass on.
  GMARK_CSS_Computed_Style * raw = nullptr;
  ASSERT_EQ(gmark_cssom_document_computed_style(p.doc, gmark_css_markup_handle(p.el("#a")), "::backdrop", 10, &raw), GMARK_CSS_OK);
  EXPECT_NE(raw, nullptr);
  gmark_css_computed_free(raw);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

TEST(MarkupTreeShadow, TheStyledTreeIsTheFlatTree) {
  Page p("<!DOCTYPE html><html><head></head><body><div id=h><template shadowrootmode=open><style>slot{width:40px} ::slotted(b){width:inherit} b{width:9px}</style>"
         "s<slot></slot><i id=i></i></template><b id=b>y</b><!--c--><u slot=none></u>t</div></body></html>");
  const std::vector<std::string> want = {"<html>", " <head>", " <body>", "  <div>", "   <style>", "    'slot{width:40px} ::slotted(b){width:inherit} b{width:9px}'",
      "   's'", "   <slot>", "    <b>", "     'y'", "    't'", "   <i>"};
  EXPECT_EQ(walk(p.t()), want);
  GMARK_Tree_Node * host = p.el("#h");
  GMARK_Tree_Node * b = p.el("#b");
  EXPECT_EQ(glay_unit_cmp(width_of(p, b, GLAY_PSEUDO_NONE), px(40)), 0) << "a slotted element inherits from its slot, and the shadow tree's type rule does not reach it";
  const GLAY_StyledTree * t = p.t();
  GLAY_Node slot = t->parent(t->user, b);
  ASSERT_NE(slot, nullptr);
  EXPECT_EQ(t->parent(t->user, slot), host);
}
