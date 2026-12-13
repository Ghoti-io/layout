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
 * The fuzz harness for layout: the input chooses a tree, its style values and the space it is laid out in, or a run of
 * operations on lengths. It asserts, and aborts on a breach:
 *
 * - arithmetic on lengths is exact until it saturates, against a model in 128 bits, with the flag set exactly when it
 *   did (design.md §2);
 * - a layout ends in success, or in a refusal of a limit or of a feature, never in an internal error;
 * - every fragment's size is not negative;
 * - a layout after a change (of a style, a text or the viewport) gives the fragments a new context gives.
 *
 * Fonts: every family is the face of the file GLAY_FUZZ_FONT names (third_party/fonts/Ahem.ttf by default); without
 * the file there is no font table and text is refused, which is reported and not fatal.
 */

#include <ghoti.io/font/blob.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/tree.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

#define REQUIRE(c)                                                                                                     \
  do {                                                                                                                 \
    if (!(c)) {                                                                                                        \
      std::fprintf(stderr, "fuzz: %s:%d: %s\n", __FILE__, __LINE__, #c);                                               \
      std::abort();                                                                                                    \
    }                                                                                                                  \
  } while (0)

struct Input {
  const uint8_t * p;
  size_t n;
  uint8_t byte() {
    if (!n) {
      return 0;
    }
    n--;
    return *p++;
  }
  size_t below(size_t k) {
    return byte() % k;
  }
  int64_t raw() {
    static const int64_t edges[] = {0, 1, -1, 63, 64, 65, INT32_MAX, -(int64_t)INT32_MAX, INT32_MAX - 1,
        (int64_t)INT32_MAX + 1, INT64_MAX, INT64_MIN + 1, (int64_t)1 << 40, -((int64_t)1 << 40)};
    uint8_t k = byte();
    if (k < 128) {
      return edges[k % (sizeof edges / sizeof *edges)];
    }
    int64_t v = 0;
    for (int i = 0; i < 4; i++) {
      v = (v << 8) | byte();
    }
    return (int32_t)v;
  }
};

/* ---- arithmetic on lengths ---- */

int64_t saturated(__int128 v, bool * clamped) {
  if (v > INT32_MAX) {
    *clamped = true;
    return INT32_MAX;
  }
  if (v < -(__int128)INT32_MAX) {
    *clamped = true;
    return -(int64_t)INT32_MAX;
  }
  return (int64_t)v;
}

void fuzz_units(Input & in) {
  bool clamped = false, expect = false;
  int64_t start = in.raw();
  GLAY_Unit acc = glay_unit_from_raw(start, &clamped);
  int64_t model = saturated(start, &expect);
  REQUIRE(glay_unit_to_raw(acc) == model && clamped == expect);
  GLAY_MarginStrut strut;
  std::memset(&strut, 0, sizeof strut);
  while (in.n) {
    uint8_t op = in.byte();
    bool c = false, e = false;
    int64_t v = in.raw();
    bool vc = false;
    GLAY_Unit b = glay_unit_from_raw(v, &vc);
    int64_t bm = glay_unit_to_raw(b);
    switch (op % 4) {
    case 0:
      acc = glay_unit_add(acc, b, &c);
      model = saturated((__int128)model + bm, &e);
      break;
    case 1:
      acc = glay_unit_sub(acc, b, &c);
      model = saturated((__int128)model - bm, &e);
      break;
    case 2: {
      int32_t num = (int32_t)in.raw(), den = (int32_t)in.raw();
      acc = glay_unit_mul_div(acc, num, den, GLAY_ROUND_ZERO, &c);
      __int128 product = (__int128)model * num;
      if (den == 0) {
        e = product != 0;
        model = product > 0 ? INT32_MAX : product < 0 ? -(int64_t)INT32_MAX : 0;
      }
      else {
        model = saturated(product / den, &e);
      }
      break;
    }
    default:
      glay_margin_strut_append(&strut, b);
      (void)glay_margin_strut_sum(&strut);
      break;
    }
    REQUIRE(glay_unit_to_raw(acc) == model);
    REQUIRE(c == e);
  }
}

/* ---- trees ---- */

const char * const kTags[] = {"div", "span", "p", "br", "b", "ruby", "rt", "ul", "li", "details", "summary", "img",
    "wbr", "rp", "rtc", "input", "bdi", "q", "h1", "video"};

const char * const kTexts[] = {"X", " ", "XX XXXX", "\n", "\t", "XX\xc2\xad" "XX", "\xe6\x97\xa5\xe6\x9c\xac",
    "\xe0\xb8\xa0\xe0\xb8\xb2\xe0\xb8\xa9\xe0\xb8\xb2", " XXXXXXXXXXXXXXXXXXXXXXXX ", "\xd7\x90\xd7\x91 X", "-",
    "http://x.y/zz", "\xe2\x80\x8b", "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb", "1,000.5", ""};

const char * const kValues[] = {"0px", "1px", "-1px", "7px", "33554431px", "-33554432px", "1e9px", "-1e9px", "50%",
    "1e7%", "-200%", "0.01px", "calc(100% - 1e9px)", "calc(1e9px + 1e9px)", "auto", "min-content", "max-content",
    "fit-content(10px)", "none", "2em", "1e6em", "100vw", "3cqw", "stretch", "normal", "0", "1", "1e30"};

const char * const kProperties[] = {"width", "height", "min-width", "max-width", "min-height", "max-height",
    "margin-left", "margin-top", "margin-bottom", "margin-right", "padding-left", "padding-top", "padding-right",
    "padding-bottom", "border-left-width", "border-top-width", "font-size", "line-height", "letter-spacing",
    "word-spacing", "text-indent", "vertical-align", "text-underline-offset", "block-size", "inline-size",
    "aspect-ratio", "tab-size", "contain-intrinsic-width", "contain-intrinsic-height", "perspective", "translate",
    "scale", "rotate", "offset-distance", "text-box-edge"};

const char * const kKeywords[] = {"display:block", "display:inline", "display:inline-block", "display:none",
    "display:contents", "display:flow-root", "display:list-item", "display:ruby", "overflow:hidden", "overflow:scroll",
    "overflow:clip", "writing-mode:vertical-rl", "writing-mode:vertical-lr", "writing-mode:sideways-lr",
    "direction:rtl", "white-space:pre", "white-space:nowrap", "word-break:break-all", "overflow-wrap:anywhere",
    "text-align:justify", "text-align:center", "text-align:end", "box-sizing:border-box", "container-type:inline-size",
    "container-type:size", "contain:strict", "contain:layout", "content-visibility:hidden", "content-visibility:auto",
    "text-wrap:balance", "text-wrap:pretty", "line-clamp:2", "text-overflow:ellipsis", "hyphens:manual",
    "transform:rotate(30deg)", "transform-style:preserve-3d", "border-left-style:solid", "scrollbar-gutter:stable",
    "text-box:trim-both cap alphabetic", "initial-letter:3", "position:relative", "float:left", "columns:3",
    "display:table", "display:flex", "offset-path:circle(50%)", "zoom:2", "text-orientation:upright",
    "text-combine-upright:all", "align-content:center", "margin-trim:block", "ruby-position:under"};

template <size_t N> const char * pick(Input & in, const char * const (&a)[N]) {
  return a[in.below(N)];
}

std::string declarations(Input & in) {
  std::string s;
  for (size_t i = in.below(4); i; i--) {
    if (in.below(2)) {
      s += pick(in, kKeywords);
    }
    else {
      s += pick(in, kProperties);
      s += ':';
      s += pick(in, kValues);
    }
    s += ';';
  }
  return s;
}

std::string body_of(Input & in) {
  std::string html;
  std::vector<const char *> open;
  for (int steps = 0; steps < 48 && in.n; steps++) {
    switch (in.below(3)) {
    case 0: {
      const char * tag = pick(in, kTags);
      html += std::string("<") + tag + " style=\"" + declarations(in) + "\">";
      std::string t = tag;
      if (t != "br" && t != "img" && t != "wbr" && t != "input") {
        open.push_back(tag);
      }
      break;
    }
    case 1:
      html += pick(in, kTexts);
      break;
    default:
      if (!open.empty()) {
        html += std::string("</") + open.back() + ">";
        open.pop_back();
      }
      break;
    }
  }
  while (!open.empty()) {
    html += std::string("</") + open.back() + ">";
    open.pop_back();
  }
  return html;
}

const GMARK_CSS_Registry * registry() {
  static GMARK_CSS_Registry * r = [] {
    GMARK_CSS_Registry * out = nullptr;
    REQUIRE(gmark_css_registry_new(nullptr, &out) == GMARK_CSS_OK);
    return out;
  }();
  return r;
}

/* Every family is the one face. */
GLAY_Result match(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * faces[1];
  faces[0] = static_cast<const GFNT_Face *>(user);
  out->faces = faces;
  out->variations = nullptr;
  out->count = query->family_count ? 1 : 0;
  return GLAY_OK;
}

const GLAY_Fonts * fonts() {
  static GLAY_Fonts table;
  static bool made = [] {
    static GFNT_Blob * blob = nullptr;
    static GFNT_Face * face = nullptr;
    const char * path = std::getenv("GLAY_FUZZ_FONT");
    if (gfnt_blob_create_file(path ? path : "third_party/fonts/Ahem.ttf", nullptr, nullptr, &blob, nullptr) != GFNT_OK ||
        gfnt_face_load(blob, 0, nullptr, nullptr, &face, nullptr) != GFNT_OK) {
      std::fprintf(stderr, "fuzz: no font file; text is refused\n");
      return false;
    }
    table.size = sizeof table;
    table.match = &match;
    table.user = face;
    return true;
  }();
  return made ? &table : nullptr;
}

uint32_t all_rendered(void *, const void *) {
  return GMARK_CSSOM_ELEMENT_STATE_ALL;
}

struct Page {
  GMARK_Tree_Document * markup = nullptr;
  GMARK_CSS_Markup_Adapter * css = nullptr;
  GMARK_CSS_Selector_Match_Options mo{};
  GMARK_CSSOM_Document * doc = nullptr;
  GMARK_CSSOM_Markup_Binding * binding = nullptr;
  GLAY_MarkupTree * adapter = nullptr;

  bool build(const std::string & body, bool quirks) {
    std::string html = std::string(quirks ? "" : "<!DOCTYPE html>") + "<html><head><style>html,body{margin:0;padding:0}"
        "body{font:10px/10px Ahem}</style></head><body>" + body + "</body></html>";
    GMARK_HTML_Result hr;
    std::memset(&hr, 0, sizeof hr);
    GMARK_HTML_Status hs = gmark_html_parse(html.data(), html.size(), nullptr, &markup, &hr);
    gmark_html_result_free(&hr);
    if (hs != GMARK_HTML_OK || gmark_css_markup_adapter_new(markup, nullptr, &css) != GMARK_CSS_OK) {
      return false;
    }
    mo = gmark_css_markup_match_options(css);
    GMARK_CSSOM_Config c = gmark_cssom_config_default();
    c.registry = registry();
    c.element_interface = gmark_css_markup_interface(css);
    c.match_options = &mo;
    c.tree_version = &gmark_cssom_markup_tree_version;
    c.tree_version_user = markup;
    c.element_state = &all_rendered;
    REQUIRE(gmark_cssom_document_new(&c, &doc) == GMARK_CSS_OK);
    REQUIRE(gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_STANDARD, nullptr, nullptr) == GMARK_CSS_OK);
    REQUIRE(gmark_cssom_document_register_html_presentational_hints(doc, nullptr, nullptr) == GMARK_CSS_OK);
    GMARK_CSSOM_Markup_Options bo = gmark_cssom_markup_options_default();
    REQUIRE(gmark_cssom_markup_binding_new(doc, gmark_cssom_document_scope(doc), markup, &bo, &binding) == GMARK_CSS_OK);
    REQUIRE(gmark_cssom_markup_sync(binding, nullptr) == GMARK_CSS_OK);
    GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
    o.document = doc;
    o.tree = markup;
    o.registry = registry();
    REQUIRE(glay_markup_tree_create(&o, &adapter, nullptr) == GLAY_OK);
    return true;
  }
  ~Page() {
    glay_markup_tree_destroy(adapter);
    gmark_cssom_markup_binding_free(binding);
    gmark_cssom_document_release(doc);
    gmark_css_markup_adapter_free(css);
    gmark_tree_document_free(markup);
  }
};

void ignore_refusal(void *, const GLAY_Refusal *) {
}

GLAY_Context * context_for(const Page & p, GLAY_DocumentMode mode) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = fonts();
  o.tree = glay_markup_tree_interface(p.adapter);
  o.registry = registry();
  o.strict = false;
  o.refused = &ignore_refusal;
  o.mode = mode;
  static GLAY_Limits limits;
  limits.max_boxes = 4096;
  limits.max_fragments = 16384;
  limits.max_text_bytes = 4096;
  o.limits = &limits;
  GLAY_Context * c = nullptr;
  REQUIRE(glay_context_create(&o, &c, nullptr) == GLAY_OK);
  return c;
}

/* One fragment tree, flattened: each fragment's box's node, size, offset and flags, in preorder. */
void flatten(const GLAY_Fragment * root, std::vector<int64_t> & out) {
  struct Item {
    const GLAY_Fragment * f;
    GLAY_LogicalOffset at;
  };
  std::vector<Item> todo(1, {root, {glay_unit_zero(), glay_unit_zero()}});
  while (!todo.empty()) {
    Item it = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(it.f);
    GLAY_LogicalSize size = glay_fragment_size(it.f);
    REQUIRE(glay_unit_to_raw(size.inline_size) >= 0 && glay_unit_to_raw(size.block_size) >= 0);
    GLAY_LogicalRect o = glay_fragment_overflow(it.f);
    out.push_back(b ? (int64_t)(uintptr_t)glay_box_node(b) : 0);
    out.push_back(glay_unit_to_raw(it.at.inline_offset));
    out.push_back(glay_unit_to_raw(it.at.block_offset));
    out.push_back(glay_unit_to_raw(size.inline_size));
    out.push_back(glay_unit_to_raw(size.block_size));
    out.push_back(glay_unit_to_raw(o.offset.inline_offset));
    out.push_back(glay_unit_to_raw(o.offset.block_offset));
    out.push_back(glay_unit_to_raw(o.size.inline_size));
    out.push_back(glay_unit_to_raw(o.size.block_size));
    out.push_back(glay_fragment_clamped(it.f));
    out.push_back((int64_t)glay_fragment_child_count(it.f));
    for (size_t i = glay_fragment_child_count(it.f); i-- > 0;) {
      todo.push_back({glay_fragment_child(it.f, i), glay_fragment_child_offset(it.f, i)});
    }
  }
}

bool run(GLAY_Context * c, const GLAY_Environment & env, const GLAY_ContainingBlock * block, std::vector<int64_t> & out) {
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error error;
  std::memset(&error, 0, sizeof error);
  GLAY_Result r = block ? glay_context_layout_embedded(c, block, &env, &res, &error)
                        : glay_context_layout(c, &env, &res, &error);
  out.clear();
  if (r != GLAY_OK) {
    if (r != GLAY_ERR_LIMIT && r != GLAY_ERR_UNSUPPORTED) {
      std::fprintf(stderr, "fuzz: layout failed with %d: %s (%s)\n", (int)r, error.message ? error.message : "",
          error.field ? error.field : "");
      std::abort();
    }
    return false;
  }
  flatten(glay_layout_result_fragment(res), out);
  glay_layout_result_unref(res);
  return true;
}

GLAY_Unit length(Input & in) {
  static const int32_t px[] = {0, 1, 7, 100, 800, 1280, 100000, 33554431};
  bool c = false;
  return glay_unit_from_px_int(px[in.below(sizeof px / sizeof *px)], &c);
}

void fuzz_tree(Input & in) {
  uint8_t flags = in.byte();
  GLAY_Environment env;
  std::memset(&env, 0, sizeof env);
  env.version = 1;
  env.viewport_width = length(in);
  env.viewport_height = length(in);
  GLAY_ContainingBlock block = {length(in), length(in)};
  const GLAY_ContainingBlock * embedded = (flags & 2) ? &block : nullptr;
  GLAY_DocumentMode mode = (flags & 1) ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS;
  std::string restyle = declarations(in);
  std::string retext = pick(in, kTexts);
  size_t target = in.byte();
  std::string body = body_of(in);
  Page p;
  if (!p.build(body, flags & 1)) {
    return;
  }
  GLAY_Context * c = context_for(p, mode);
  std::vector<int64_t> first, again, scratch;
  if (run(c, env, embedded, first)) {
    /* Change an element's style or a text, or the viewport or rectangle, and lay out again. */
    GMARK_Tree_Node * root = gmark_tree_document_root(p.markup);
    std::vector<GMARK_Tree_Node *> nodes;
    for (GMARK_Tree_Node * n = root; n;) {
      if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT || gmark_tree_node_kind(n) == GMARK_TREE_KIND_TEXT) {
        nodes.push_back(n);
      }
      GMARK_Tree_Node * next = gmark_tree_node_first_child(n);
      while (!next && n != root) {
        next = gmark_tree_node_next_sibling(n);
        if (!next) {
          n = gmark_tree_node_parent(n);
        }
      }
      n = next;
    }
    switch ((flags >> 2) % 3) {
    case 0:
      if (!nodes.empty()) {
        GMARK_Tree_Node * n = nodes[target % nodes.size()];
        if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT) {
          (void)gmark_tree_element_set_attribute(n, nullptr, nullptr, "style", restyle.data(), restyle.size());
        }
        else {
          (void)gmark_tree_node_set_data(n, retext.data(), retext.size());
        }
        REQUIRE(gmark_cssom_markup_sync(p.binding, nullptr) == GMARK_CSS_OK);
        GLAY_Change change = {n, gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? GLAY_CHANGE_STYLE : GLAY_CHANGE_TEXT};
        REQUIRE(glay_context_changed(c, &change, 1, nullptr) == GLAY_OK);
      }
      break;
    case 1:
      env.version = 2;
      env.viewport_width = length(in);
      env.viewport_height = length(in);
      break;
    default:
      block.width = length(in);
      block.height = length(in);
      break;
    }
    bool ok = run(c, env, embedded, again);
    GLAY_Context * fresh = context_for(p, mode);
    bool fresh_ok = run(fresh, env, embedded, scratch);
    REQUIRE(ok == fresh_ok);
    REQUIRE(again == scratch);
    glay_context_destroy(fresh);
  }
  glay_context_destroy(c);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  Input in = {data, size};
  if (!size) {
    return 0;
  }
  if (in.below(8) == 0) {
    fuzz_units(in);
  }
  else {
    fuzz_tree(in);
  }
  return 0;
}
