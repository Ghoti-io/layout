/*
 * SPDX-License-Identifier: LGPL-3.0-only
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

// A page laid out with its CSSOM given the layout, for the tests that read what getComputedStyle() does.

#ifndef GHOTI_IO_LAYOUT_TESTS_CSSOM_DOC_H
#define GHOTI_IO_LAYOUT_TESTS_CSSOM_DOC_H

#include "test_helpers.h"

#include <map>
#include <string>

namespace {

// What a view source says is scrolled.
struct Scrolls {
  std::map<const void *, double> block, inline_;
  GLAY_ViewSource source{};
  Scrolls() {
    source.size = sizeof source;
    source.user = this;
    source.state = &state;
  }
  static bool state(void * user, const void * node, int pseudo, GLAY_ScrollState * out) {
    Scrolls * s = static_cast<Scrolls *>(user);
    if (pseudo != GLAY_PSEUDO_NONE) {
      return false;
    }
    out->block_offset = U(s->block.count(node) ? s->block[node] : 0);
    out->inline_offset = U(s->inline_.count(node) ? s->inline_[node] : 0);
    return true;
  }
};

struct Cssom {
  GLAY_CSSOM * c = nullptr;
  explicit Cssom(const GMARK_CSSOM_Layout_Interface * host = nullptr) {
    GLAY_CSSOMOptions o = glay_cssom_options_default();
    o.host = host;
    EXPECT_EQ(glay_cssom_create(&o, &c, nullptr), GLAY_OK);
  }
  Cssom(const Cssom &) = delete;
  Cssom & operator=(const Cssom &) = delete;
  ~Cssom() {
    glay_cssom_destroy(c);
  }
};

// A page laid out, with the layout given to its document's CSSOM. Members are destroyed in reverse order: the object
// last, as the document holds a copy of its interface.
struct Doc {
  Cssom cssom;
  Scrolls scrolls;
  Page page;
  Context context;
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * result = nullptr;

  explicit Doc(const std::string & body, const std::string & sheet = "", bool lay_out_skipped = false, bool strict = true,
      const char * whole = nullptr)
      : page(body, sheet, false, false, nullptr, nullptr, nullptr, glay_cssom_interface(cssom.c), whole),
        context(page, strict, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, lay_out_skipped) {
    env.view = &scrolls.source;
  }
  ~Doc() {
    glay_layout_result_unref(result);
  }
  void lay() {
    glay_layout_result_unref(result);
    result = nullptr;
    GLAY_Error error{};
    ASSERT_EQ(glay_context_layout(context.c, &env, &result, &error), GLAY_OK) << (error.message ? error.message : "");
    ASSERT_EQ(glay_cssom_set_layout(cssom.c, context.c, result, &env, &error), GLAY_OK)
        << (error.message ? error.message : "");
  }
  // getComputedStyle(element, pseudo).getPropertyValue(name); "!<status>" where the read fails.
  std::string read(const char * selector, const char * name, const char * pseudo = nullptr) {
    GMARK_CSSOM_Decl * decl = nullptr;
    char * text = nullptr;
    size_t length = 0;
    GMARK_CSS_Status st = gmark_cssom_computed_style(page.doc, page.el(selector), pseudo,
        pseudo ? std::strlen(pseudo) : 0, &decl);
    if (st == GMARK_CSS_OK) {
      st = gmark_cssom_decl_get_property_value(decl, name, std::strlen(name), &text, &length);
    }
    std::string out = st == GMARK_CSS_OK ? std::string(text, length) : "!" + std::to_string(st);
    gmark_cssom_buffer_free(nullptr, text);
    gmark_cssom_decl_release(decl);
    return out;
  }
};

} // namespace

#endif
