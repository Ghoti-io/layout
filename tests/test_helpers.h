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

// What the unit tests share: a Markup page with the HTML Standard's user-agent sheet, a layout context over it, and
// the fonts the tests set text in (Ahem, the web-platform-tests' font, which tools/fonts/fetch.sh fetches by its pin).

#ifndef GHOTI_IO_GLAY_TEST_HELPERS_H
#define GHOTI_IO_GLAY_TEST_HELPERS_H

#include <gtest/gtest.h>

#include <ghoti.io/font/blob.h>
#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/tree.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ostream>
#include <string>
#include <vector>

/**
 * The test fonts: Ahem, loaded once from $GLAY_AHEM or else third_party/fonts/Ahem.ttf (relative to the library's
 * root, where `make test` runs). `any_family`: every query matches Ahem (so the user-agent sheet's `serif` sets in
 * it); otherwise only the family `Ahem` does and any other query has no face. A font that cannot be loaded fails the
 * test that asked, naming the fetch.
 */
const GLAY_Fonts * glay_test_fonts(bool any_family);

/** The Ahem face the test fonts give, or NULL (and a failure) when it cannot be loaded. */
const GFNT_Face * glay_test_ahem();


inline const GMARK_CSS_Registry * registry() {
  static GMARK_CSS_Registry * r = [] {
    GMARK_CSS_Registry * out = nullptr;
    EXPECT_EQ(gmark_css_registry_new(nullptr, &out), GMARK_CSS_OK);
    return out;
  }();
  return r;
}

inline int32_t px(double v) {
  GLAY_Unit u{};
  bool c = false;
  EXPECT_TRUE(glay_unit_from_px(v, &u, &c));
  return glay_unit_to_raw(u);
}

inline GLAY_Unit U(double v) {
  GLAY_Unit u{};
  bool c = false;
  EXPECT_TRUE(glay_unit_from_px(v, &u, &c));
  return u;
}

inline uint32_t all_rendered(void *, const void *) {
  return GMARK_CSSOM_ELEMENT_STATE_ALL;
}

// A page: markup's tree, its CSSOM document with the HTML user-agent sheet, the binding, the adapter.
// A document's top layer, as a caller holds it: what showModal() and showPopover() would have shown, in order. A Page
// made with one resolves its ids, opens its modal dialogs, gives the elements `:modal` or `:popover-open` and
// `overlay: auto`, and names them to the adapter.
struct TopLayer {
  struct Shown {
    std::string id;
    bool modal = false;
  };
  std::vector<Shown> shown;
  std::vector<const GMARK_Tree_Node *> nodes; // the list the adapter reads, which a test may change
  std::vector<bool> modal;                    // of `nodes`, as they were first shown
  // The implicit anchor element of an element (a popover's invoker).
  std::vector<std::pair<const GMARK_Tree_Node *, const GMARK_Tree_Node *>> invokers = {};
  static const GMARK_Tree_Node * invoker(void * user, const GMARK_Tree_Node * element) {
    for (const auto & pair : static_cast<TopLayer *>(user)->invokers) {
      if (pair.first == element) {
        return pair.second;
      }
    }
    return nullptr;
  }

  static TopLayer *& current() {
    static TopLayer * t = nullptr;
    return t;
  }
  static const GMARK_Tree_Node * element(void * user, size_t index) {
    TopLayer * t = static_cast<TopLayer *>(user);
    return index < t->nodes.size() ? t->nodes[index] : nullptr;
  }
  static bool in(void *, GMARK_CSS_Element_Handle element) {
    for (const GMARK_Tree_Node * n : current()->nodes) {
      if (n == element) {
        return true;
      }
    }
    return false;
  }
  static uint64_t state(void *, const GMARK_Tree_Node * element) {
    TopLayer * t = current();
    for (size_t i = 0; i < t->nodes.size(); i++) {
      if (t->nodes[i] == element) {
        return t->modal[i] ? GMARK_CSS_STATE_MODAL : GMARK_CSS_STATE_POPOVER_OPEN;
      }
    }
    return 0;
  }
};

// While one lives, a Page's styles are computed at this device pixel ratio and viewport() gives it: what is laid out is then in device px.
struct AtRatio {
  static double & now() {
    static double ratio = 1;
    return ratio;
  }
  explicit AtRatio(double ratio) : before(now()) { now() = ratio; }
  ~AtRatio() { now() = before; }
  AtRatio(const AtRatio &) = delete;
  AtRatio & operator=(const AtRatio &) = delete;
  double before;
};

struct Page {
  GMARK_CSS_Element_Interface elements{}; // markup's, with the top layer's when there is one
  GMARK_Tree_Document * markup = nullptr;
  GMARK_CSS_Markup_Adapter * css = nullptr;
  GMARK_CSS_Selector_Match_Options mo{};
  GMARK_CSSOM_Document * doc = nullptr;
  GMARK_CSSOM_Markup_Binding * binding = nullptr;
  GLAY_MarkupTree * adapter = nullptr;
  GLAY_FontMetrics * metrics = nullptr; // the font-metric callbacks of the document's environment, or none

  // `quirks`: no doctype, so Markup parses the page in quirks mode, and the HTML Standard's quirks sheet is registered.
  // `modules`: the CSS modules' own UA rules too (CSS Lists 3's ::marker rules), as the corpus driver has them.
  // `metric_fonts`: markup's font-metric callbacks are answered from this table (font_metrics.h); none: markup assumes.
  // `markup_options`: the caller's options of markup's element interface (the states it adds: `state`, `backing_state`,
  // `pseudo_state`), which the document matches selectors with.
  // `layout_interface`: what answers the document's used values and timelines (cssom.h), or nothing.
  // `whole`: a whole document's markup, in place of the page built around `body` and `sheet`.
  // `user_agent`: false for a document without the user agent's rules, some of which no author can override.
  explicit Page(const std::string & body, const std::string & sheet = "", bool quirks = false, bool modules = false,
      const GLAY_Fonts * metric_fonts = nullptr, const GMARK_CSS_Markup_Options * markup_options = nullptr,
      TopLayer * top = nullptr, const GMARK_CSSOM_Layout_Interface * layout_interface = nullptr, const char * whole = nullptr,
      bool user_agent = true) {
    std::string html = whole ? std::string(whole)
                             : std::string(quirks ? "" : "<!DOCTYPE html>") + "<html><head><style>html,body{margin:0;padding:0}" +
            sheet + "</style></head><body>" + body + "</body></html>";
    GMARK_HTML_Result hr;
    std::memset(&hr, 0, sizeof hr);
    EXPECT_EQ(gmark_html_parse(html.data(), html.size(), nullptr, &markup, &hr), GMARK_HTML_OK);
    gmark_html_result_free(&hr);
    GMARK_CSS_Markup_Options shown{};
    if (top) {
      shown.state = TopLayer::state;
      markup_options = &shown;
      TopLayer::current() = top;
      for (const TopLayer::Shown & s : top->shown) {
        GMARK_Tree_Node * n = el(("#" + s.id).c_str());
        top->nodes.push_back(n);
        top->modal.push_back(s.modal);
        if (s.modal) {
          EXPECT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "open", "", 0), GMARK_TREE_OK);
        }
      }
    }
    EXPECT_EQ(gmark_css_markup_adapter_new(markup, markup_options, &css), GMARK_CSS_OK);
    mo = gmark_css_markup_match_options(css);
    GMARK_CSSOM_Config c = gmark_cssom_config_default();
    c.registry = registry();
    elements = *gmark_css_markup_interface(css);
    if (top) {
      elements.top_layer = TopLayer::in;
    }
    c.element_interface = &elements;
    c.match_options = &mo;
    c.tree_version = &gmark_cssom_markup_tree_version;
    c.tree_version_user = markup;
    c.element_state = &all_rendered;
    c.layout = layout_interface;
    GMARK_CSS_Environment env = gmark_css_environment_default();
    env.device_pixel_ratio = AtRatio::now();
    c.environment = &env;
    if (metric_fonts) {
      EXPECT_EQ(glay_font_metrics_create(metric_fonts, nullptr, &metrics, nullptr), GLAY_OK);
      EXPECT_EQ(glay_font_metrics_environment(metrics, &env, nullptr), GLAY_OK);
    }
    EXPECT_EQ(gmark_cssom_document_new(&c, &doc), GMARK_CSS_OK);
    if (user_agent) {
      EXPECT_EQ(gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_STANDARD, nullptr, nullptr), GMARK_CSS_OK);
    }
    if (modules) {
      EXPECT_EQ(gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_CSS_MODULES, nullptr, nullptr), GMARK_CSS_OK);
    }
    // The HTML Standard's presentational hints, as a browser has them (ol's start and reversed, li's value).
    EXPECT_EQ(gmark_cssom_document_register_html_presentational_hints(doc, nullptr, nullptr), GMARK_CSS_OK);
    if (quirks) {
      EXPECT_EQ(gmark_tree_document_mode(markup), GMARK_TREE_MODE_QUIRKS);
      EXPECT_EQ(gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_QUIRKS, nullptr, nullptr), GMARK_CSS_OK);
    }
    GMARK_CSSOM_Markup_Options bo = gmark_cssom_markup_options_default();
    EXPECT_EQ(gmark_cssom_markup_binding_new(doc, gmark_cssom_document_scope(doc), markup, &bo, &binding), GMARK_CSS_OK);
    sync();
    GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
    o.document = doc;
    o.tree = markup;
    o.registry = registry(); // container queries are answered from layout's boxes
    if (top) {
      o.top_layer = TopLayer::element;
      o.top_layer_user = top;
      o.implicit_anchor = TopLayer::invoker;
      o.implicit_anchor_user = top;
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
    glay_font_metrics_destroy(metrics);
  }
  void sync() {
    EXPECT_EQ(gmark_cssom_markup_sync(binding, nullptr), GMARK_CSS_OK);
  }
  GMARK_Tree_Node * el(const char * selector) const {
    GMARK_Tree_Node * n = nullptr;
    EXPECT_EQ(gmark_tree_query_selector(gmark_tree_document_root(markup), selector, std::strlen(selector), nullptr, &n, nullptr),
        GMARK_TREE_OK);
    return n;
  }
  // A test may stand another styled tree in for the adapter's (one that wraps it), set before a Context is made.
  const GLAY_StyledTree * tree = nullptr;
  const GLAY_StyledTree * t() const {
    return tree ? tree : glay_markup_tree_interface(adapter);
  }
};

inline GLAY_Environment viewport(double w = 1280, double h = 800, uint64_t version = 1) {
  GLAY_Environment e{};
  e.version = version;
  e.viewport_width = U(w);
  e.viewport_height = U(h);
  e.device_pixel_ratio = AtRatio::now();
  return e;
}

struct Refused {
  std::vector<std::string> features;
  std::vector<const void *> nodes;
  std::vector<GLAY_Pseudo> pseudos;
  static void fn(void * user, const GLAY_Refusal * r) {
    static_cast<Refused *>(user)->features.push_back(std::string(r->feature) + " (" + r->step + ")");
    static_cast<Refused *>(user)->nodes.push_back(r->node);
    static_cast<Refused *>(user)->pseudos.push_back(r->pseudo);
  }
  // Whether each refusal was reported once (a feature of a node and pseudo-element), for a context that
  // laid out once: one that several sites find is still one refusal.
  bool once() const {
    for (size_t i = 0; i < features.size(); i++) {
      for (size_t j = 0; j < i; j++) {
        if (nodes[i] == nodes[j] && pseudos[i] == pseudos[j] && features[i] == features[j]) {
          return false;
        }
      }
    }
    return true;
  }
};

struct Context {
  GLAY_Context * c = nullptr;
  Refused refused;
  // `fonts`: the test fonts (every family is Ahem) unless another table, or none, is named. `hyphenation`: the
  // patterns `hyphens: auto` uses, by language, or none.
  Context(const Page & p, bool strict = true, GLAY_DocumentMode mode = GLAY_DOCUMENT_NO_QUIRKS,
      const GLAY_Fonts * fonts = glay_test_fonts(true), const std::vector<GLAY_HyphenationPatterns> * hyphenation = nullptr, bool lay_out_skipped = false,
      uint32_t math_extensions = 0, const GLAY_Allocator * allocator = nullptr, bool promised = false, bool release_pages = false) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.restyles_reported = o.check_restyles = promised;
    o.allocator = allocator;
    o.lay_out_skipped_contents = lay_out_skipped;
    o.release_pages = release_pages;
    o.math_extensions = math_extensions;
    if (hyphenation) {
      o.hyphenation = hyphenation->data();
      o.hyphenation_count = hyphenation->size();
    }
    o.fonts = fonts;
    o.font_metrics = p.metrics;
    o.tree = p.t();
    o.registry = registry();
    o.strict = strict;
    o.mode = mode;
    if (!strict) {
      o.refused = &Refused::fn;
      o.refused_user = &refused;
    }
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  }
  Context(const Context &) = delete;
  Context & operator=(const Context &) = delete;
  ~Context() {
    glay_context_destroy(c);
  }
};

/**
 * What a layout took, counted and not timed, so that it is the same however busy the machine is: the layouts and
 * measures of boxes, and in the programs `make check-work` links to a library that counts them, the basic blocks of the
 * library and of layout-inline that ran (0 elsewhere). A loop is counted at every turn, whatever it does there; what
 * another library does inside one call is not.
 */
struct Work {
  uint64_t layouts = 0, measures = 0, blocks = 0;
};

/** Lays the page of a context out once, and with `paint` makes its paint list. */
Work glay_test_work(const Context & cx, const GLAY_Environment & env, bool paint = false);

/**
 * Expects that `times` the input took no more than `times` the layouts and measures, and no more than 1.05
 * times `times` the blocks. What does not grow with the input makes it less.
 */
void glay_test_expect_linear(const Work & small, const Work & large, unsigned times, const std::string & what);

// A box's border box in the initial containing block, physical, in 1/64 px: {x, y, width, height}.
struct Rect {
  int32_t x, y, w, h;
  bool operator==(const Rect & o) const {
    return x == o.x && y == o.y && w == o.w && h == o.h;
  }
};

inline std::ostream & operator<<(std::ostream & os, const Rect & r) {
  return os << "{" << r.x / 64.0 << ", " << r.y / 64.0 << ", " << r.w / 64.0 << ", " << r.h / 64.0 << "}";
}

inline Rect R(double x, double y, double w, double h) {
  return Rect{px(x), px(y), px(w), px(h)};
}

#endif // GHOTI_IO_GLAY_TEST_HELPERS_H
