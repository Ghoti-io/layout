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


// Documents laid out in pages (CSS Paged Media 3): the boxes of pages, their names and sides, and what is on each. The numbers of the
// tables are Chromium 159's where nothing else is said.

#include "fragments.h"

#include <algorithm>
#include <set>
#include <cstring>

using namespace fragments;

namespace {

const char * const kNames = "@page a{margin-left:10px}@page b{margin-left:20px}@page c{margin-left:30px}";

std::string said(const GLAY_Error & e) {
  return std::string(e.field ? e.field : "") + ": " + (e.message ? e.message : "");
}

struct Printed {
  std::vector<GLAY_Page> pages;
  std::string error;
  int passes = 0; // how often all pages were laid out
  Printed() = default;
  Printed(const Printed &) = delete;
  Printed(Printed && o) noexcept : pages(std::move(o.pages)), error(std::move(o.error)), passes(o.passes) {
    o.pages.clear();
  }
  ~Printed() {
    for (GLAY_Page & p : pages) {
      glay_page_release(&p);
    }
  }
};

// `was`: the pages of the same document from before a change; `later`: how wide the pages after the first are, if not as that one; `safe`: the
// inset the printer leaves blank at the top, and 1px, 2px and 3px less clockwise from there.
Printed print(GLAY_Context * c, double width = 400, double height = 400, size_t most = 40, const Printed * was = nullptr, double later = 0, double safe = 0, int passes = 8, double second = 0) {
  GLAY_Environment env = viewport(480, 288);
  Printed out;
  while (out.pages.size() < most) {
    GLAY_PageInput in{};
    GLAY_Page page{};
    GLAY_Error e{};
    in.size = sizeof in;
    page.size = sizeof page;
    in.number = static_cast<uint32_t>(out.pages.size() + 1);
    in.width = U(second > 0 && out.pages.size() == 1 ? second : later > 0 && !out.pages.empty() ? later : width);
    in.height = U(height);
    for (int i = 0; safe > 0 && i < 4; i++) {
      in.safe_inset[i] = U(safe - i);
    }
    in.after = out.pages.empty() ? nullptr : out.pages.back().next;
    in.was = was && out.pages.size() < was->pages.size() ? &was->pages[out.pages.size()] : nullptr;
    if (glay_context_layout_page(c, &in, &env, &page, &e) != GLAY_OK) {
      out.error = said(e);
      return out;
    }
    out.pages.push_back(page);
    out.passes += !page.next;
    if (!page.next && (glay_context_pages_settled(c) || out.passes == passes)) {
      return out;
    }
    if (!page.next) { // a positioned box begins on a page that was laid out before it was found
      for (GLAY_Page & p : out.pages) {
        glay_page_release(&p);
      }
      out.pages.clear();
    }
  }
  out.error = "no end";
  return out;
}

std::string num(double v) {
  std::ostringstream o;
  o.precision(7);
  o << v;
  return o.str();
}

// Every box of an element with an id of one letter, as `id page:x,y+widthxheight`, by id and page. `seen`: what of it the page area shows.
std::string placed(const Page & p, const Printed & all, bool seen = false) {
  std::map<std::string, std::string> at;
  std::map<const void *, std::string> ids;
  for (char k = 'a'; k <= 'z'; k++) {
    if (const void * el = p.el((std::string("#") + k).c_str())) {
      ids[el] = std::string(1, k);
    }
  }
  struct Walk {
    std::map<std::string, std::string> & at;
    std::map<const void *, std::string> & ids;
    size_t page;
    const double * area;
    void go(const GLAY_Fragment * f, double x, double y, const void * parent) {
      const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
      const GLAY_LogicalSize own = glay_fragment_size(f);
      const bool across = flow->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
      const GLAY_Unit w = across ? own.inline_size : own.block_size, h = across ? own.block_size : own.inline_size;
      const GLAY_Box * box = glay_fragment_box(f);
      const void * node = box && glay_box_pseudo(box) == GLAY_PSEUDO_NONE ? glay_box_node(box) : nullptr;
      auto it = node && node != parent ? ids.find(node) : ids.end();
      if (it != ids.end()) {
        double left = x, top = y, right = x + glay_unit_to_px(w), bottom = y + glay_unit_to_px(h);
        if (area) {
          left = std::max(left, area[0]), top = std::max(top, area[1]), right = std::min(right, area[2]), bottom = std::min(bottom, area[3]);
        }
        if (!area || (right > left && bottom > top)) {
          std::string & s = at[it->second];
          s += (s.empty() ? "" : " ") + std::to_string(page) + ":" + num(left) + "," + num(top) + "+" + num(right - left) + "x" + num(bottom - top);
        }
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        const GLAY_Fragment * k = glay_fragment_child(f, i);
        const GMARK_CSS_Flow * kf = glay_fragment_flow(k);
        GLAY_LogicalRect r{glay_fragment_child_offset(f, i), glay_fragment_size(k)};
        if ((kf->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB) != across) {
          std::swap(r.size.inline_size, r.size.block_size);
        }
        GLAY_PhysicalRect q{};
        EXPECT_EQ(glay_logical_to_physical(flow, w, h, &r, &q, nullptr), GLAY_OK);
        go(k, x + glay_unit_to_px(q.x), y + glay_unit_to_px(q.y), node ? node : parent);
      }
    }
  };
  for (size_t i = 0; i < all.pages.size(); i++) {
    const GLAY_Fragment * page = glay_layout_result_fragment(all.pages[i].result);
    double area[4] = {0, 0, 0, 0};
    if (glay_fragment_child_count(page)) { // (a page's logical sides are its physical ones)
      const GLAY_LogicalOffset o = glay_fragment_child_offset(page, 0);
      const GLAY_Fragment * in = glay_fragment_child(page, 0);
      const GLAY_LogicalSize z = glay_fragment_size(in);
      const bool across = glay_fragment_flow(in)->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
      area[0] = glay_unit_to_px(o.inline_offset);
      area[1] = glay_unit_to_px(o.block_offset);
      area[2] = area[0] + glay_unit_to_px(across ? z.inline_size : z.block_size);
      area[3] = area[1] + glay_unit_to_px(across ? z.block_size : z.inline_size);
    }
    Walk{at, ids, i + 1, seen ? area : nullptr}.go(page, 0, 0, nullptr);
  }
  std::string out;
  for (const auto & [id, where] : at) {
    out += (out.empty() ? "" : " | ") + id + " " + where;
  }
  return out;
}

// Every fragment of a page, in tree order: where it is in the one around it, and its size.
std::string flat(const GLAY_Page & page) {
  std::string out;
  std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(page.result)};
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      const GLAY_LogicalSize size = glay_fragment_size(glay_fragment_child(f, i));
      for (GLAY_Unit u : {at.inline_offset, at.block_offset, size.inline_size, size.block_size}) {
        out += px(glay_unit_to_raw(u)) + " ";
      }
      todo.push_back(glay_fragment_child(f, i));
    }
    out += "| ";
  }
  return out;
}

// The pages' sizes, once for pages that follow each other with the same one.
std::string sizes(const Printed & all) {
  std::string out, last;
  for (const GLAY_Page & p : all.pages) {
    const std::string s = num(glay_unit_to_px(p.width)) + "x" + num(glay_unit_to_px(p.height));
    out += s == last ? "" : (out.empty() ? "" : " ") + s;
    last = s;
  }
  return std::to_string(all.pages.size()) + " of " + out;
}

// The margin boxes of a page, by their initials (`tlc`, `tl`, `tc`), in tree order: where each is, and with `text` its first line in it.
std::string margins(const GLAY_Page & page, bool text = false) {
  static const char * const names[] = {"tlc", "tl", "tc", "tr", "trc", "rt", "rm", "rb", "brc", "br", "bc", "bl", "blc", "lb", "lm", "lt"};
  const GLAY_Fragment * all = glay_layout_result_fragment(page.result);
  std::string out;
  auto rect = [](const GLAY_Fragment * f, size_t i, double at[4]) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const bool across = glay_fragment_flow(k)->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
    const GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
    const GLAY_LogicalSize z = glay_fragment_size(k);
    at[0] = glay_unit_to_px(o.inline_offset), at[1] = glay_unit_to_px(o.block_offset);
    at[2] = glay_unit_to_px(across ? z.inline_size : z.block_size), at[3] = glay_unit_to_px(across ? z.block_size : z.inline_size);
  };
  for (size_t i = 0; i < glay_fragment_child_count(all); i++) {
    const GLAY_Fragment * f = glay_fragment_child(all, i);
    const GLAY_Box * box = glay_fragment_box(f);
    const int area = box ? glay_box_pseudo(box) - GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER : -1;
    double at[4], in[4];
    if (area < 0 || area > 15) {
      continue;
    }
    rect(all, i, at);
    out += (out.empty() ? "" : " | ") + std::string(names[area]) + " " + num(at[0]) + "," + num(at[1]) + "+" + num(at[2]) + "x" + num(at[3]);
    if (text && glay_fragment_child_count(f) == 1) {
      rect(f, 0, in);
      out += " at " + num(in[0]) + "," + num(in[1]) + "+" + num(in[2]) + "x" + num(in[3]);
    }
  }
  return out;
}

// The text of what is in a box, in tree order.
std::string text_in(const GLAY_Box * box) {
  std::string out;
  for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
    size_t n = 0;
    const char * t = glay_box_text(k, &n);
    out += (t ? std::string(t, n) : "") + text_in(k);
  }
  return out;
}

// The text of each margin box of a page, each by itself in brackets.
std::string words(const GLAY_Page & page) {
  const GLAY_Fragment * all = glay_layout_result_fragment(page.result);
  std::string out;
  for (size_t i = 0; i < glay_fragment_child_count(all); i++) {
    const GLAY_Box * box = glay_fragment_box(glay_fragment_child(all, i));
    if (box && glay_box_pseudo(box) != GLAY_PSEUDO_NONE && glay_box_first_child(box)) { // (the footnote area has none)
      out += "[" + text_in(glay_box_first_child(box)) + "]";
    }
  }
  return out;
}

std::string words(const Printed & all) {
  std::string out;
  for (const GLAY_Page & p : all.pages) {
    out += (out.empty() ? "" : " ") + words(p);
  }
  return out;
}

std::string block(const char * id, const std::string & style = "", const std::string & height = "20px") {
  return std::string("<div id=") + id + " style=\"height:" + height + ";" + style + "\"></div>";
}

} // namespace

// The measure results are let go when the last page is laid out: laid again, the pages measure again, and are the same.
TEST(Page, TheLastPageLetsGoOfMeasureResults) {
  std::string body;
  for (int i = 0; i < 12; i++) {
    body += "<div class=w><div class=m>XX XXX</div></div>";
  }
  Page p(body, "body{margin:0;font:10px/10px Ahem}.w{width:max-content;break-inside:avoid;height:60px}.m{width:min-content}@page{size:200px 200px;margin:0}");
  Context cx(p);
  const Printed first = print(cx.c);
  ASSERT_EQ(first.error, "");
  ASSERT_GT(first.pages.size(), 1u);
  const uint64_t measures = glay_context_stats(cx.c).measures;
  ASSERT_GT(measures, 0u);
  const Printed again = print(cx.c);
  ASSERT_EQ(again.error, "");
  ASSERT_EQ(again.pages.size(), first.pages.size());
  EXPECT_GT(glay_context_stats(cx.c).measures, measures);
  EXPECT_EQ(sizes(again), sizes(first));
  EXPECT_EQ(words(again), words(first));
  for (size_t i = 0; i < first.pages.size(); i++) {
    const GLAY_Fragment * a = glay_layout_result_fragment(first.pages[i].result);
    const GLAY_Fragment * b = glay_layout_result_fragment(again.pages[i].result);
    EXPECT_EQ(glay_fragment_child_count(a), glay_fragment_child_count(b)) << i;
  }
}

// Every fragment of a page, depth first: where it is in its parent, how large, and what it holds.
void every_fragment(const GLAY_Fragment * f, std::string * out) {
  const GLAY_LogicalSize s = glay_fragment_size(f);
  *out += " " + std::to_string(glay_unit_to_raw(s.inline_size)) + "x" + std::to_string(glay_unit_to_raw(s.block_size));
  size_t length = 0;
  const GLAY_Box * b = glay_fragment_box(f);
  if (const char * text = b ? glay_box_text(b, &length) : nullptr) {
    *out += "'" + std::string(text, length) + "'";
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
    *out += " @" + std::to_string(glay_unit_to_raw(at.inline_offset)) + "," + std::to_string(glay_unit_to_raw(at.block_offset)) + "(";
    every_fragment(glay_fragment_child(f, i), out);
    *out += ")";
  }
}

std::string every(const Printed & all) {
  std::string out;
  for (const GLAY_Page & page : all.pages) {
    out += "\npage:";
    every_fragment(glay_layout_result_fragment(page.result), &out);
  }
  return out;
}

// A context told to let finished pages go lays the same pages, the first time and again: text that goes on, a grid and a
// table that pages divide, a float, a fixed box, "page n of m" and a counter of a later page.
TEST(Page, LettingFinishedPagesGoChangesNoPage) {
  std::string body = "<div id=h>XX</div><p><a id=r href=#z></a>";
  for (int i = 0; i < 60; i++) {
    body += "XXXX XX XXXXXX ";
  }
  body += "</p><div class=g>";
  for (int i = 0; i < 40; i++) {
    body += "<div>XXX XX</div>";
  }
  body += "</div><div class=f>XX XX XX</div><table>";
  for (int i = 0; i < 30; i++) {
    body += "<tr><td>XX</td><td>XXXX XXXX</td></tr>";
  }
  body += "</table><p id=z>XX</p>";
  Page p(body,
      "body{margin:0;font:10px/10px Ahem}.g{display:grid;grid-template-columns:1fr 1fr}.f{float:left;width:40px}#h{position:fixed;top:0;right:0}"
      "#r::after{content:target-counter(attr(href),page)}"
      "@page{size:120px 100px;margin:10px;@bottom-center{content:counter(page) ' of ' counter(pages)}}",
      false, true);
  Context kept(p, false);
  Context let_go(p, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, nullptr, false, true);
  const Printed a = print(kept.c, 120, 100, 200);
  const Printed b = print(let_go.c, 120, 100, 200);
  ASSERT_EQ(a.error, "");
  ASSERT_EQ(b.error, "");
  ASSERT_GT(a.pages.size(), 4u);
  EXPECT_EQ(b.passes, a.passes);
  EXPECT_EQ(every(b), every(a));
  const Printed again = print(let_go.c, 120, 100, 200);
  ASSERT_EQ(again.error, "");
  EXPECT_EQ(every(again), every(a));
}

// A record of one pass, and a second pass whose pages are given only as they are needed: the index of the divided boxes and the paint lists
// say what those of all the pages do, and a page that is not as recorded, or a needed one that is missing, is refused.
TEST(Page, PagesLaidAgainOnceSettledAreTheSamePages) {
  /* A fixed box is repeated on every page and a positioned one is found by a later page than it begins on: both are told of in a
     further pass, and what was told holds for every pass after it, as long as nothing has changed. */
  Page p("<div id=a style='height:250px'>X</div><div id=f style='position:fixed;bottom:0'>X</div>"
         "<div id=g style='position:absolute;top:20px;height:200px;width:10px'></div>",
      "body{margin:0;font:10px/10px Ahem}@page{size:100px 100px;margin:0}");
  Context cx(p);
  const Printed first = print(cx.c, 100, 100);
  ASSERT_EQ(first.error, "");
  ASSERT_EQ(first.passes, 2);
  const std::string want = placed(p, first);
  for (int again = 0; again < 3; again++) {
    const Printed next = print(cx.c, 100, 100);
    EXPECT_EQ(next.passes, 1) << again;
    EXPECT_EQ(placed(p, next), want) << again;
  }
}

TEST(Page, ARecordStandsForThePagesThatAreNotAtHand) {
  std::string body = "<div id=a style='border:3px solid;background:silver'>";
  for (int i = 0; i < 60; i++) {
    body += "<p>XXXX <span id=s style='border:1px solid'>XXXXXX XX XXXX XX</span> XX</p>";
  }
  body += "</div><table><thead><tr><th>XX</th></tr></thead>";
  for (int i = 0; i < 30; i++) {
    body += "<tr><td>XX</td></tr>";
  }
  body += "</table>";
  Page p(body, "body{margin:0;font:10px/10px Ahem}p{margin:0}@page{size:120px 100px;margin:10px;@bottom-center{content:counter(page)}}", false, true);
  Context whole(p);
  const Printed all = print(whole.c, 120, 100, 200);
  ASSERT_EQ(all.error, "");
  const size_t n = all.pages.size();
  ASSERT_GT(n, 6u);
  std::vector<const GLAY_LayoutResult *> every_result;
  for (const GLAY_Page & page : all.pages) {
    every_result.push_back(page.result);
  }
  GLAY_FragmentIndex * full = nullptr;
  ASSERT_EQ(glay_fragment_index_create_pages(nullptr, every_result.data(), n, &full, nullptr), GLAY_OK);

  GLAY_PageLedger * ledger = nullptr;
  GLAY_Error e{};
  ASSERT_EQ(glay_page_ledger_create(nullptr, &ledger, &e), GLAY_OK);
  {
    Context first(p, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, nullptr, false, true);
    Printed one = print(first.c, 120, 100, 200);
    ASSERT_EQ(one.error, "");
    for (const GLAY_Page & page : one.pages) {
      ASSERT_EQ(glay_page_ledger_add(ledger, page.result, &e), GLAY_OK) << said(e);
    }
  }
  ASSERT_EQ(glay_page_ledger_count(ledger), n);
  EXPECT_EQ(glay_page_ledger_check(ledger, 0, all.pages[1].result, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_page_ledger_check(ledger, n, all.pages[1].result, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_page_ledger_add(ledger, nullptr, &e), GLAY_ERR_INVALID);
  size_t not_needed = 0;
  for (size_t at = 0; at < n; at++) {
    ASSERT_EQ(glay_page_ledger_check(ledger, at, all.pages[at].result, &e), GLAY_OK) << at << " " << said(e);
    std::vector<const GLAY_LayoutResult *> given(n, nullptr);
    for (size_t i = 0; i < n; i++) {
      if (glay_page_ledger_needs(ledger, at, i)) {
        given[i] = all.pages[i].result;
      }
      else {
        not_needed++;
      }
    }
    ASSERT_NE(given[at], nullptr);
    GLAY_FragmentIndex * part = nullptr;
    ASSERT_EQ(glay_fragment_index_create_recorded(nullptr, ledger, given.data(), &part, &e), GLAY_OK) << said(e);
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(all.pages[at].result)};
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
      GLAY_FragmentIndexEntry a, b;
      if (!glay_fragment_index_find(full, f, &a)) {
        continue;
      }
      ASSERT_TRUE(glay_fragment_index_find(part, f, &b));
      EXPECT_EQ(b.index, a.index);
      EXPECT_EQ(b.count, a.count);
      EXPECT_EQ(b.start_broken, a.start_broken);
      EXPECT_EQ(b.end_broken, a.end_broken);
      EXPECT_EQ(b.past, a.past);
      EXPECT_EQ(b.copy, a.copy);
      EXPECT_EQ(glay_unit_cmp(b.before, a.before), 0);
      EXPECT_EQ(glay_unit_cmp(b.whole, a.whole), 0);
      EXPECT_EQ(glay_fragment_index_count(part, a.box), glay_fragment_index_count(full, a.box));
    }
    glay_fragment_index_destroy(part);
    GLAY_PaintList * a = nullptr;
    GLAY_PaintList * b = nullptr;
    ASSERT_EQ(glay_context_paint_list_page(whole.c, every_result.data(), n, at, &a, &e), GLAY_OK) << said(e);
    ASSERT_EQ(glay_context_paint_list_recorded(whole.c, ledger, given.data(), at, &b, &e), GLAY_OK) << said(e);
    ASSERT_EQ(glay_paint_list_count(b), glay_paint_list_count(a)) << at;
    for (size_t i = 0; i < glay_paint_list_count(a); i++) {
      EXPECT_EQ(glay_paint_list_item(b, i)->kind, glay_paint_list_item(a, i)->kind);
      EXPECT_EQ(glay_paint_list_item(b, i)->fragment, glay_paint_list_item(a, i)->fragment);
    }
    glay_paint_list_destroy(a);
    glay_paint_list_destroy(b);
  }
  EXPECT_GT(not_needed, 0u) << "a long document, of which each page needs only some";
  std::vector<const GLAY_LayoutResult *> none(n, nullptr);
  GLAY_PaintList * list = nullptr;
  EXPECT_EQ(glay_context_paint_list_recorded(whole.c, ledger, none.data(), 0, &list, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(list, nullptr);
  EXPECT_EQ(glay_context_paint_list_recorded(whole.c, ledger, every_result.data(), n, &list, &e), GLAY_ERR_INVALID);
  GLAY_FragmentIndex * x = nullptr;
  every_result[1] = all.pages[0].result;
  EXPECT_EQ(glay_fragment_index_create_recorded(nullptr, ledger, every_result.data(), &x, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(x, nullptr);
  glay_fragment_index_destroy(full);
  glay_page_ledger_destroy(ledger);
}

// Its size, margins, padding and border, and what is over-constrained (CSS Paged Media 3, 7.1).
TEST(Page, ItsBoxIsSizedByItsRules) {
  struct Case {
    const char * page, * size, * at; // the first page's box, and `i` on it, which is 20px high
    const char * more = "";
  };
  for (const Case & k : std::vector<Case>{
           {"", "480x288", "0,0+480x20"},
           {"size:auto", "480x288", "0,0+480x20"},
           {"size:portrait", "288x480", "0,0+288x20"},
           {"size:landscape", "480x288", "0,0+480x20"},
           // A page of millimetres is the nearest size in units, not the one below: Chromium makes 148mm 559 24/64 px (559.370 exact), and
           // Firefox 182mm 687 52/60 (687.874 exact).
           {"size:A5", "559.375x793.7031", "0,0+559.375x20"},
           {"size:A4 landscape", "1122.516x793.7031", "0,0+1122.516x20"},
           {"size:landscape A5", "793.7031x559.375", "0,0+793.7031x20"},
           {"size:JIS-B5", "687.875x971.3438", "0,0+687.875x20"},
           {"size:ledger", "1056x1632", "0,0+1056x20"},
           {"size:letter portrait", "816x1056", "0,0+816x20"},
           {"size:ledger landscape", "1632x1056", "0,0+1632x20"},
           {"size:300px", "300x300", "0,0+300x20"},
           {"size:300px 200px", "300x200", "0,0+300x20"},
           {"size:20em 10em", "320x160", "0,0+320x20"},
           {"size:20em 10em;font-size:20px", "400x200", "0,0+400x20"},
           {"size:calc(100px + 5em) 200px", "180x200", "0,0+180x20"},
           {"size:0 100px;margin:10px", "480x288", "10,10+460x20"},
           {"size:0 0", "480x288", "0,0+480x20"}, // no page is of no size: as `auto`, in both pinned browsers
           {"size:300px 200px;margin:10%", "300x200", "30,20+240x20"},
           {"size:400px;margin:10% 20px 30px 40px", "400x400", "40,40+340x20"},
           {"size:400px;margin:auto;width:200px;height:100px", "400x400", "100,150+200x20"},
           {"size:400px;width:200px;height:100px", "200x100", "0,0+200x20"},
           {"size:400px;width:200px;margin:0 0 0 auto", "400x400", "200,0+200x20"},
           {"size:400px;width:600px;height:500px", "600x500", "0,0+600x20"},
           {"size:400px;margin:10px;padding:20px;border:5px solid", "400x400", "35,35+330x20"},
           // "Behavior for properties not included in CSS 2.1 is undefined" (CSS Paged Media 3, "Page Properties"): as Chromium. The writing
           // mode is for the margin boxes to inherit, and for the page's logical sides.
           {"size:400px;margin:10px;padding:20px;box-sizing:border-box;width:200px", "220x400", "30,30+160x20"},
           {"size:400px;writing-mode:vertical-rl;margin-block-start:100px", "400x400", "0,0+300x20"},
           {"size:400px;writing-mode:vertical-rl", "400x400", "0,0+400x20"},
           // CSS Logical 1: `margin-block-start` applies to "Same as margin-top", and maps by the flow the page inherits from the root (Chromium; Firefox drops it).
           {"size:400px;margin-block-start:30px;margin-inline-start:10px", "400x400", "10,30+390x20"},
           {"size:400px;margin-inline-start:30px", "400x400", "0,0+370x20", "html{direction:rtl}"},
           {"size:400px;width:100px;min-width:300px", "300x400", "0,0+300x20"},
           {"size:400px;max-height:100px", "400x100", "0,0+400x20"},
           {"size:400px;margin:300px", "480x288", "0,0+480x20"},
           {"size:400px;margin:0 300px", "480x288", "0,0+480x20"},
           {"size:400px;margin:300px 0", "480x288", "0,0+480x20"},
           {"size:400px;font-size:20px;margin:1em", "400x400", "20,20+360x20"},
           {"size:400px;margin:1em", "400x400", "30,30+340x20", "html{font-size:30px}"},
           {"size:400px;margin:1rem;font-size:7px", "400x400", "30,30+340x20", "html{font-size:30px}"},
           // Viewport units here are of the caller's page, 480 by 288.
           {"size:400px;margin:10vw", "400x400", "48,48+304x20"},
           {"size:400px;padding:10svw", "400x400", "48,48+304x20"},
           {"size:400px;width:50vw;height:50vh", "240x144", "0,0+240x20"},
           {"size:100vw 100vh", "480x288", "0,0+480x20"},
           {"size:400px;font-size:10vw;margin:1em", "400x400", "48,48+304x20"},
           {"size:400px;margin:calc(10px + 5vw)", "400x400", "34,34+332x20"},
           // (Chromium has 32 here, from the area this very margin leaves: it computes the root more than once.)
           {"size:400px;margin:1rem", "400x400", "48,48+304x20", "html{font-size:10vw}"},
           {"size:400px;--m:12px;margin:var(--m)", "400x400", "12,12+376x20"},
           {"size:400px;margin:10px !important}@page{margin:20px", "400x400", "10,10+380x20"},
           {"size:400px;width:anchor-size(width)", "400x400", "0,0+400x20"},
       }) {
    Page p(block("i"), std::string("@page{") + k.page + "}" + k.more);
    Context cx(p);
    Printed all = print(cx.c, 480, 288);
    EXPECT_EQ(all.error, "") << k.page;
    ASSERT_FALSE(all.pages.empty()) << k.page;
    EXPECT_EQ(sizes(all), std::string("1 of ") + k.size) << k.page;
    EXPECT_EQ(placed(p, all), std::string("i 1:") + k.at) << k.page;
    EXPECT_EQ(all.pages[0].rotation, 0);
  }
}

// Every page is the initial containing block of what is on it.
TEST(Page, WhatGoesOnTakesTheSizeOfEachPage) {
  struct Case {
    const char * sheet;
    std::string body;
    const char * pages, * at;
  };
  for (const Case & k : std::vector<Case>{
           {"html,body{height:100%}@page{margin:50px}", "<div id=i style='width:50%;height:50%'></div>", "1 of 400x400", "i 1:50,50+150x150"},
           {"@page :first{margin-right:100px}", block("i", "", "500px"), "2 of 400x400", "i 1:0,0+300x400 2:0,0+400x100"},
           {"@page :first{size:300px 200px}", block("i", "", "500px"), "2 of 300x200 400x400", "i 1:0,0+300x200 2:0,0+400x300"},
           {"@page a{size:300px 200px}", block("i") + block("j", "page:a", "250px") + block("k"), "4 of 400x400 300x200 400x400",
               "i 1:0,0+400x20 | j 2:0,0+300x200 3:0,0+300x50 | k 4:0,0+400x20"},
           {"@page{margin:50px}", block("i", "margin-top:30px") + block("j", "margin-top:30px;break-before:page"), "2 of 400x400",
               "i 1:50,80+300x20 | j 2:50,80+300x20"},
           {"body{margin:8px}", block("i", "", "500px"), "2 of 400x400", "i 1:8,8+384x392 2:8,0+384x108"},
           {"html{padding:10px;border:3px solid}", block("i", "", "500px"), "2 of 400x400", "i 1:13,13+374x387 2:13,0+374x113"},
           // The break before `k` is avoided, so the one before `j` is taken: the page is laid out a second time to stop there.
           {"", block("i", "", "300px") + block("j", "", "80px") + block("k", "contain:size;break-before:avoid", "40px"), "2 of 400x400",
               "i 1:0,0+400x300 | j 2:0,0+400x80 | k 2:0,80+400x40"},
           {"@page{max-height:100px}", block("i", "", "250px"), "3 of 400x100", "i 1:0,0+400x100 2:0,0+400x100 3:0,0+400x50"},
           {"html{writing-mode:vertical-rl}", "<div id=i style='width:500px'></div>", "2 of 400x400", "i 1:0,0+400x400 2:300,0+100x400"},
           {"body{font:20px/1 Ahem}", "<div id=i style='width:100px;orphans:1;widows:1'>" + std::string(60, 'X') + "</div>", "1 of 400x400", "i 1:0,0+100x20"},
           // The principal writing mode is the body's (CSS Writing Modes 4, 8), and the root element is divided with it.
           {"body{writing-mode:vertical-rl;margin:0}", "<div id=i style='width:500px'></div>", "2 of 400x400", "i 1:0,0+400x400 2:300,0+100x400"},
           {"body{writing-mode:vertical-rl;margin:0}", "<div id=i style='width:50px'></div><div id=j style='width:50px;break-before:page'></div>",
               "2 of 400x400", "i 1:350,0+50x400 | j 2:350,0+50x400"},
       }) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(sizes(all), k.pages) << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
  }
}

// What no break may divide and no page holds is on as many as it needs, each of which shows what the ones before did not: a box, a line,
// what overflows either. A margin that ends at a break or begins after one adds no page.
TEST(Page, WhatOverflowsGoesOnOnTheNext) {
  struct Case {
    const char * what, * sheet, * body, * pages, * at;
  };
  for (const Case & k : std::vector<Case>{
           {"o1 1: block 900", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='height:900px;'></div><div id=j style='height:20px'></div>",
               "4 of 400x400", "i 1:50,50+300x300 2:50,50+300x300 3:50,50+300x300 | j 4:50,50+300x20"},
           {"o1 2: size containment 900", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='height:900px;contain:size;'></div><div id=j style='height:20px'></div>",
               "4 of 400x400", "i 1:50,50+300x300 2:50,50+300x300 3:50,50+300x300 | j 4:50,50+300x20"},
           {"o1 3: in a block", "@page{margin:50px}html,body{margin:0}",
               "<div id=o><div id=i style='height:900px;contain:size;width:50px'></div><div id=j style='height:20px'></div></div><div id=k style='height:10px;'></div>",
               "4 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300 | j 4:50,50+300x20 | k 4:50,70+300x10 | o 1:50,50+300x300 2:50,50+300x300 3:50,50+300x300 4:50,50+300x20"},
           {"a flex column, and what follows the item", "@page{margin:50px}html,body{margin:0}",
               "<div id=o style='display:flex;flex-direction:column'><div id=i style='height:900px;contain:size;width:50px'></div><div id=j style='height:20px'></div></div>",
               "4 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300 | j 4:50,50+300x20 | o 1:50,50+300x300 2:50,50+300x300 3:50,50+300x300 4:50,50+300x20"},
           {"a grid, and what follows the item", "@page{margin:50px}html,body{margin:0}",
               "<div id=o style='display:grid'><div id=i style='height:900px;contain:size;width:50px'></div><div id=j style='height:20px'></div></div>",
               "4 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300 | j 4:50,50+300x20 | o 1:50,50+300x300 2:50,50+300x300 3:50,50+300x300 4:50,50+300x20"},
           {"a grid, over a row of a given height", "@page{margin:50px}html,body{margin:0}",
               "<div id=o style='display:grid;grid-template-rows:200px'><div id=i style='height:900px;contain:size;width:50px'></div><div id=j style='height:20px'></div></div>",
               "3 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300 | j 1:50,250+300x20 | o 1:50,50+300x220"},
           {"a grid, over a row of a given height that a page divides", "@page{margin:50px}html,body{margin:0}",
               "<div id=o style='display:grid;grid-template-rows:500px'><div id=i style='height:900px;contain:size;width:50px'></div><div id=j style='height:20px'></div></div>",
               "3 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300 | j 2:50,250+300x20 | o 1:50,50+300x300 2:50,50+300x220"},
           {"o1 4: inline-block 900, br", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='display:inline-block;height:900px;width:50px;vertical-align:top'></div><br><div id=j style='height:20px'></div>",
               "4 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300 | j 4:50,50+300x20"},
           {"o1 5: inline-block 900, text", "@page{margin:50px}html,body{margin:0}body{font:10px/1 Ahem}",
               "<div id=o><div id=i style='display:inline-block;height:900px;width:50px'></div></div><div id=j style='height:20px'></div>",
               "4 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300 | j 4:50,52+300x20 | o 1:50,50+300x300 2:50,50+300x300 3:50,50+300x300 4:50,50+300x2"},
           {"o1 6: two text lines of 900", "@page{margin:50px}html,body{margin:0}",
               "<div id=o style='font:20px/900px Ahem'><span id=i>X</span><br><span id=j>X</span></div>",
               "6 of 400x400", "i 2:50,190+20x20 | j 5:50,190+20x20 | o 1:50,50+300x300 2:50,50+300x300 3:50,50+300x300 4:50,50+300x300 5:50,50+300x300 6:50,50+300x300"},
           {"o1 7: inline-block with blocks", "@page{margin:50px}html,body{margin:0}body{font:10px/1 Ahem}",
               "<div id=o style='display:inline-block;width:100px'><div id=i style='height:200px;'></div><div id=k style='height:200px;'></div><div id=l style='height:200px;'></div></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "i 1:50,50+100x200 | j 3:50,52+300x20 | k 1:50,250+100x100 2:50,50+100x100 | l 2:50,150+100x200 | o 1:50,50+100x300 2:50,50+100x300"},
           {"o1 8: contained 500 of 900", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='contain:size;height:500px'><div id=k style='height:900px;width:50px'></div></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "i 1:50,50+300x300 2:50,50+300x200 | j 2:50,250+300x20 | k 1:50,50+50x300 2:50,50+50x300 3:50,50+50x300"},
           {"o1 9: contained 200 of 500", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='contain:size;height:200px'><div id=k style='height:500px;width:50px'></div></div><div id=j style='height:20px'></div>",
               "2 of 400x400", "i 1:50,50+300x200 | j 1:50,250+300x20 | k 1:50,50+50x300 2:50,50+50x200"},
           {"o1 10: relative, over the bottom", "@page{margin:50px}html,body{margin:0}",
               "<div  style='height:280px;'></div><div id=i style='height:40px;position:relative;top:0;margin-top:-20px'></div><div id=j style='height:20px'></div>",
               "2 of 400x400", "i 1:50,310+300x40 | j 2:50,50+300x20"},
           {"o1 12: relative -40 at the start", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='height:20px;position:relative;top:-40px'></div><div id=j style='height:20px'></div>",
               "1 of 400x400", "j 1:50,70+300x20"},
           {"o1 16: overflow of a height", "@page{margin:50px}html,body{margin:0}",
               "<div id=o style='height:280px;padding-top:240px;box-sizing:border-box'><div id=i style='height:100px;'></div></div><div id=j style='height:20px'></div>",
               "2 of 400x400", "i 1:50,290+300x60 2:50,50+300x40 | j 1:50,330+300x20 | o 1:50,50+300x280"},
           {"o1 17: slice, then a slice that does not fit", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='height:840px;contain:size;width:20px'></div><div id=o style='width:50px'><div id=k style='height:150px;contain:size;'></div></div><div id=j style='height:20px'></div>",
               "4 of 400x400", "i 1:50,50+20x300 2:50,50+20x300 3:50,50+20x240 | j 4:50,200+300x20 | k 4:50,50+50x150 | o 4:50,50+50x150"},
           {"o1 20: slice, border under it", "@page{margin:50px}html,body{margin:0}",
               "<div id=o style='border-bottom:150px solid'><div id=i style='height:450px;contain:size;'></div></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "i 1:50,50+300x300 2:50,50+300x150 | j 3:50,50+300x20 | o 1:50,50+300x300 2:50,50+300x300"},
           {"o1 21: root margin 900", "@page{margin:50px}html{margin-top:900px}body{margin:0}",
               "<div id=j style='height:20px'></div>",
               "2 of 400x400", "j 2:50,50+300x20"},
           {"o1 22: root margin 350", "@page{margin:50px}html{margin-top:350px}body{margin:0}",
               "<div id=j style='height:20px'></div>",
               "2 of 400x400", "j 2:50,50+300x20"},
           {"o1 23: root margin 280, monolith 40", "@page{margin:50px}html{margin-top:280px}body{margin:0}",
               "<div id=i style='height:40px;contain:size;'></div>",
               "2 of 400x400", "i 2:50,50+300x40"},
           {"o1 25: margin 350, empty block of content", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='height:150px;margin-bottom:400px'></div><div id=k style='height:0px;'></div><div id=j style='height:10px;'></div>",
               "2 of 400x400", "i 1:50,50+300x150 | j 2:50,50+300x10"},
           {"o1 26: trailing margin 400", "@page{margin:50px}html,body{margin:0}",
               "<div id=i style='height:150px;margin-bottom:400px'></div>",
               "1 of 400x400", "i 1:50,50+300x150"},
           {"o1 27: trailing margin in the body", "@page{margin:50px}html{margin:0}body{margin:0 0 400px}",
               "<div id=i style='height:150px;'></div>",
               "1 of 400x400", "i 1:50,50+300x150"},
           {"o1 28: trailing padding", "@page{margin:50px}html{margin:0}body{margin:0;padding-bottom:400px}",
               "<div id=i style='height:150px;'></div>",
               "2 of 400x400", "i 1:50,50+300x150"},
           {"o1 30: zoomed margins vertical", "@page{margin:0;margin-inline-start:50px}@page :first{margin-inline-start:0;margin-block-start:50px}html{writing-mode:vertical-rl}body{margin:0}",
               "<div id=i style='inline-size:100%;block-size:30px'></div><div id=j style='inline-size:100%;block-size:30px;break-before:page'></div>",
               "2 of 400x400", "i 1:320,0+30x400 | j 2:370,50+30x350"},
           // A slice takes the room of the edges that are repeated.
           {"in a box of cloned edges: block 700", "@page{margin:50px}html,body{margin:0}",
               "<div style='box-decoration-break:clone;padding-bottom:20px'><div id=i style='height:700px;contain:size'></div></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "i 1:50,50+300x300 2:50,50+300x300 3:50,50+300x100 | j 3:50,170+300x20"},
           {"in a box of cloned edges: line of 700", "@page{margin:50px}html,body{margin:0}body{font:10px/1 Ahem}",
               "<div style='box-decoration-break:clone;padding-bottom:20px'><span id=i style='display:inline-block;vertical-align:top;width:50px;height:700px'></span></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "i 1:50,50+50x300 2:50,50+50x300 3:50,50+50x100 | j 3:50,170+300x20"},
           // A repeated header has room of its own over the rest of a slice: css-tables-3 has the UA "leave room". Chromium draws it over
           // the rest, Firefox under it. `i`'s box reaches behind the header with what the page before showed; that is not painted.
           {"o1 33: table: header, slice row", "@page{margin:50px}html,body{margin:0}",
               "<div style='display:table'><div style='display:table-header-group;break-inside:avoid'><div id=h style='height:60px;width:100px'></div></div><div style='display:table-row'><div id=i style='height:270px;contain:size;'></div></div><div style='display:table-row'><div id=k style='height:50px;'></div></div></div>",
               "2 of 400x400", "h 1:50,50+100x60 2:50,50+100x60 | i 1:50,110+100x240 2:50,50+100x90 | k 2:50,140+100x50"},
           {"o1 34: table: header, slice row 700", "@page{margin:50px}html,body{margin:0}",
               "<div style='display:table'><div style='display:table-header-group;break-inside:avoid'><div id=h style='height:60px;width:100px'></div></div><div style='display:table-row'><div id=i style='height:700px;contain:size;'></div></div><div style='display:table-row'><div id=k style='height:50px;'></div></div></div>",
               "4 of 400x400", "h 1:50,50+100x60 2:50,50+100x60 3:50,50+100x60 4:50,50+100x60 | i 1:50,110+100x240 2:50,50+100x300 3:50,50+100x280 | k 3:50,330+100x20 4:50,110+100x30"},
           // What overflows a low line, past every line and box, has pages of its own: an atomic inline is not divided, so what runs
           // below it is sliced, beside what follows. Both pinned browsers.
           {"low line: inline-block of a height", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div><span id=a style='display:inline-block;height:20px;width:50px;vertical-align:top;margin-left:30px'><div id=k style='height:700px'></div></span></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "a 1:80,50+50x20 | j 1:50,70+300x20 | k 1:80,50+50x300 2:80,50+50x300 3:80,50+50x100"},
           {"low line: lines follow", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div id=o style='line-height:100px'>X <span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span><br>X<br>X<br>X<br><span id=z>X</span></div>",
               "3 of 400x400", "k 1:70,50+50x300 2:70,50+50x300 3:70,50+50x100 | o 1:50,50+300x300 2:50,50+300x200 | z 2:50,195+10x10"},
           {"low line: third line", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div style='line-height:100px'>X<br>X<br><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></div>",
               "3 of 400x400", "k 1:50,250+50x100 2:50,50+50x300 3:50,50+50x300"},
           {"low line: in a box of a height", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div style='height:30px'><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "j 1:50,80+300x20 | k 1:50,50+50x300 2:50,50+50x300 3:50,50+50x100"},
           {"low line: in a table cell", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<table style='border-spacing:0'><tr><td style='padding:0'><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></td></tr></table><div id=j style='height:20px'></div>",
               "3 of 400x400", "j 1:50,70+300x20 | k 1:50,50+50x300 2:50,50+50x300 3:50,50+50x100"},
           {"low line: in a flex item", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div style='display:flex'><div><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></div></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "j 1:50,70+300x20 | k 1:50,50+50x300 2:50,50+50x300 3:50,50+50x100"},
           {"low line: clipped", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div style='height:30px;overflow:hidden'><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></div><div id=j style='height:20px'></div>",
               "1 of 400x400", "j 1:50,80+300x20 | k 1:50,50+50x300"},
           {"low line: clipped further out", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div style='height:30px;overflow:hidden'><div><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></div></div><div id=j style='height:20px'></div>",
               "1 of 400x400", "j 1:50,80+300x20 | k 1:50,50+50x300"},
           {"low line: in columns, which overflow", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div style='columns:2'><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></div><div id=j style='height:20px'></div>",
               "1 of 400x400", "j 1:50,70+300x20 | k 1:50,50+50x300"},
           {"low line: two", "@page{margin:50px}html,body{margin:0}body{font:10px/20px Ahem}",
               "<div><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=m style='height:400px'></div></span><span style='display:inline-block;height:20px;width:50px;vertical-align:top'><div id=k style='height:700px'></div></span></div><div id=j style='height:20px'></div>",
               "3 of 400x400", "j 1:50,70+300x20 | k 1:100,50+50x300 2:100,50+50x300 3:100,50+50x100 | m 1:50,50+50x300 2:50,50+50x100"},
       }) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.what;
    EXPECT_EQ(sizes(all), k.pages) << k.what;
    EXPECT_EQ(placed(p, all, true), k.at) << k.what;
  }
}

// A flex or grid container beside floats that goes on keeps its inline size where the float is not beside it any more, and goes to the
// content edge; a block that makes a formatting context takes the room of each page. Both pinned browsers.
TEST(Page, AFlexBoxKeepsTheWidthItHadBesideAFloat) {
  struct Case {
    const char * what, * body, * at;
  };
  for (const Case & k : std::vector<Case>{
           {"a row", "<div class=f></div><div id=o style='display:flex'><div id=a class=a></div><div id=b class=a></div></div>", "a 1:100,0+150x200 2:0,0+150x100 | b 1:250,0+150x200 2:150,0+150x100 | o 1:100,0+300x200 2:0,0+300x100"},
           {"a column", "<div class=f></div><div id=o style='display:flex;flex-direction:column'><div id=a style='height:300px'></div></div>", "a 1:100,0+300x200 2:0,0+300x100 | o 1:100,0+300x200 2:0,0+300x100"},
           {"a grid", "<div class=f></div><div id=o style='display:grid;grid-template-columns:1fr 1fr'><div id=a class=a></div><div id=b class=a></div></div>", "a 1:100,0+150x200 2:0,0+150x100 | b 1:250,0+150x200 2:150,0+150x100 | o 1:100,0+300x200 2:0,0+300x100"},
           {"in a block, on a third page", "<div class=f></div><div><div id=o style='display:flex'><div id=a style='flex:1;height:500px'></div></div></div>", "a 1:100,0+300x200 2:0,0+300x200 3:0,0+300x100 | o 1:100,0+300x200 2:0,0+300x200 3:0,0+300x100"},
           {"on the right", "<div class=f style='float:right'></div><div id=o style='display:flex'><div id=a class=a></div></div>", "a 1:0,0+300x200 2:0,0+300x100 | o 1:0,0+300x200 2:0,0+300x100"},
           {"a float that goes on too", "<div class=f style='height:300px'></div><div id=o style='display:flex'><div id=a class=a></div></div>", "a 1:100,0+300x200 2:100,0+300x100 | o 1:100,0+300x200 2:100,0+300x100"},
           {"of a fixed height, overflowed", "<div class=f></div><div id=o style='display:flex;height:50px;align-items:flex-start'><div id=a style='flex:1;height:300px'></div></div>", "a 1:100,0+300x200 2:0,0+300x100 | o 1:100,0+300x50"},
           {"a block of its own context", "<div class=f></div><div id=o style='display:flow-root'><div id=a style='height:300px'></div></div>", "a 1:100,0+300x200 2:0,0+400x100 | o 1:100,0+300x200 2:0,0+400x100"},
       }) {
    Page p(k.body, "@page{size:400px 200px;margin:0}html,body{margin:0}.f{float:left;width:100px;height:100px}.a{height:300px;flex:1}");
    Context cx(p);
    Printed all = print(cx.c, 400, 200);
    EXPECT_EQ(all.error, "") << k.what;
    EXPECT_EQ(placed(p, all, true), k.at) << k.what;
  }
}

// A box beside floats whose positioned boxes alone go on keeps its place along the line, and they theirs. Both pinned browsers.
TEST(Page, APositionedBoxKeepsItsPlaceFromABoxBesideAFloat) {
  const std::string p = "<div id=p style='position:absolute;top:150px;left:10px;width:40px;height:100px'></div>", line = "<div style='height:50px'></div>";
  struct Case {
    const char * what;
    std::string body;
    const char * at;
  };
  for (const Case & k : std::vector<Case>{
           {"of a flex box", "<div class=f></div><div style='display:flex;position:relative'><div style='flex:1'>" + line + "</div>" + p + "</div>", "p 1:110,150+40x50 2:110,0+40x50"},
           {"in a flex box", "<div class=f></div><div style='display:flex'><div style='flex:1;position:relative'>" + line + p + "</div></div>", "p 1:110,150+40x50 2:110,0+40x50"},
           {"of a block of its own context", "<div class=f></div><div style='display:flow-root;position:relative'>" + line + p + "</div>", "p 1:110,150+40x50 2:110,0+40x50"},
       }) {
    Page page(k.body, "@page{size:400px 200px;margin:0}html,body{margin:0}.f{float:left;width:100px;height:100px}");
    Context cx(page);
    Printed all = print(cx.c, 400, 200);
    EXPECT_EQ(all.error, "") << k.what;
    EXPECT_EQ(placed(page, all, true), k.at) << k.what;
  }
}

// What no page holds is on each page whole, and is told from a further fragment wherever such a box can stand: so is all in it.
TEST(Page, WhatIsShownOverSaysSo) {
  const std::string in = ";width:50px;height:900px;contain:size'><span id=s>X<br>X</span></div>", box = "<div id=i style='" + in.substr(1);
  const char * whole = "i 1 2a 3a | s 1 1 2a 2a 3a 3a";
  struct Case {
    std::string what, body, want, sheet;
  };
  for (const Case & k : std::vector<Case>{{"a block", box, whole, ""}, {"a float", "<div id=i style='float:left" + in, whole, ""},
           {"a float in a line", "X <div id=i style='float:left" + in + " X", whole, ""},
           {"a positioned box", "<div style='position:relative;height:1000px'><div id=i style='position:absolute;top:0" + in + "</div>", whole, ""},
           {"an inline-block", "<div id=i style='display:inline-block" + in, whole, ""}, {"an item of a row", "<div style='display:flex'>" + box + "</div>", whole, ""},
           {"an item of a column", "<div style='display:flex;flex-direction:column'>" + box + "</div>", whole, ""},
           {"a grid item", "<div style='display:grid'>" + box + "</div>", whole, ""},
           {"a grid item over its row", "<div style='display:grid;grid-template-rows:200px'>" + box + "</div>", whole, ""},
           {"a cell", "<table cellspacing=0 cellpadding=0><tr><td id=i style='height:900px;writing-mode:vertical-rl'><span id=s>X<br>X</span></table>", whole, ""},
           {"a legend", "<fieldset style='border:0;padding:0;margin:0'><legend id=i style='padding:0" + in.substr(0, in.size() - 6) + "</legend></fieldset>", whole, ""},
           {"a fixed box", "<div style='height:900px'></div><div id=i style='position:fixed;top:0;width:50px'><span id=s>X<br>X</span></div>", whole, ""},
           {"the root", "<span id=s>X<br>X</span>", "s 1 1 2a 2a 3a 3a", "html{contain:size;height:900px}"},
           {"a line", "<span id=s>X<br>X<b style='display:inline-block;height:900px'></b><br>X</span>", "s 1 2 3a 4a 4", ""},
           {"a box that breaks", "<div id=i style='height:900px'><span id=s>X<br>X</span></div>", "i 1 2 3 | s 1 1", ""},
           {"an item that breaks", "<div style='display:flex'><div id=i style='height:900px'><span id=s>X<br>X</span></div></div>", "i 1 2 3 | s 1 1", ""},
           {"a grid item that breaks", "<div style='display:grid'><div id=i style='height:900px'><span id=s>X<br>X</span></div></div>", "i 1 2 3 | s 1 1", ""}}) {
    Page p(k.body, "html,body{margin:0}body{font:10px/1 Ahem}" + k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.what;
    std::string at[2];
    for (size_t n = 0; n < all.pages.size(); n++) {
      GLAY_PaintList * list = nullptr;
      ASSERT_EQ(glay_context_paint_list(cx.c, all.pages[n].result, &list, nullptr), GLAY_OK);
      for (size_t i = 0; i < glay_paint_list_count(list); i++) {
        const GLAY_PaintItem * it = glay_paint_list_item(list, i);
        const void * node = glay_box_node(it->box);
        if (it->kind == GLAY_PAINT_DECORATIONS && node && (node == p.el("#i") || node == p.el("#s"))) {
          at[node == p.el("#s")] += " " + std::to_string(n + 1) + (it->again ? "a" : "");
        }
      }
      glay_paint_list_destroy(list);
    }
    EXPECT_EQ((at[0].empty() ? "" : "i" + at[0] + " | ") + "s" + at[1], k.want) << k.what;
  }
}

// `page` (7.1): the page of a name begins where the names of two boxes that meet differ.
TEST(Page, ANameIsThatOfWhatBeginsOnThePage) {
  struct Case {
    std::string body;
    const char * at;
    const char * more = "";
  };
  for (const Case & k : std::vector<Case>{
           {block("i", "page:a") + block("j", "page:b"), "i 1:10,0+390x20 | j 2:20,0+380x20"},
           {block("i") + block("j", "page:a") + block("k"), "i 1:0,0+400x20 | j 2:10,0+390x20 | k 3:0,0+400x20"},
           {"<div id=f style='page:a'>" + block("i", "page:b") + block("j") + "</div>" + block("k"),
               "f 1:20,0+380x400 2:10,0+390x20 | i 1:20,0+380x20 | j 2:10,0+390x20 | k 3:0,0+400x20"},
           {block("i") + block("j", "page:b") + block("k"), "i 1:10,0+390x20 | j 2:20,0+380x20 | k 3:10,0+390x20", "body{page:a}"},
           {block("h") + block("i", "page:a", "900px") + block("k"),
               "h 1:0,0+400x20 | i 2:10,0+390x400 3:10,0+390x400 4:10,0+390x100 | k 5:0,0+400x20"},
           {"<div id=f style='page:a'>" + block("i", "", "500px") + block("j", "page:b") + block("k", "", "500px") + "</div>" + block("l"),
               "f 1:10,0+390x400 2:10,0+390x400 3:20,0+380x400 4:10,0+390x400 5:10,0+390x100 | i 1:10,0+390x400 2:10,0+390x100 | "
               "j 3:20,0+380x20 | k 4:10,0+390x400 5:10,0+390x100 | l 6:0,0+400x20"},
           {block("h") + "<table id=f style='page:a;border-spacing:0'><tr style='page:b'><td style='padding:0'>" + block("i", "width:10px") +
                   "<tr><td style='padding:0'>" + block("j", "width:10px") + "</table>" + block("k"),
               "f 2:20,0+10x400 3:10,0+10x20 | h 1:0,0+400x20 | i 2:20,0+10x20 | j 3:10,0+10x20 | k 4:0,0+400x20"},
           {block("i", "page:a") + block("j", "page:b") + block("k", "page:a"), "i 1:10,70+390x20 | j 2:20,0+380x20 | k 3:10,0+390x20",
               "@page :first{margin-top:50px}@page a:first{margin-top:70px}"},
           {block("i", "page:A") + block("j", "page:a"), "i 1:0,0+400x20 | j 2:10,0+390x20"},
           // What ends a box has its end page value, and the row a table goes on with has its own.
           {"<div>" + block("h", "page:a") + block("i", "page:b") + "</div>" + block("j", "page:b"),
               "h 1:10,0+390x20 | i 2:20,0+380x20 | j 2:20,20+380x20"},
           {"<table id=f style='page:a;border-spacing:0'><tr><td style='padding:0'>" + block("i", "width:10px") +
                   "<tr style='page:b'><td style='padding:0'>" + block("j", "width:10px") + "</table>",
               "f 1:10,0+10x400 2:20,0+10x20 | i 1:10,0+10x20 | j 2:20,0+10x20"},
       }) {
    Page p(k.body, std::string(kNames) + k.more);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.body;
  }
}

// Left and right pages, and the blank ones between them (3.3, 4.2). Neither browser makes a blank page; the text asks for it.
TEST(Page, SidesAlternateAndABreakToOneLeavesABlankPage) {
  const std::string sheet = "@page :right{margin-left:10px}@page :left{margin-left:20px}@page :blank{size:300px 200px}@page :first{margin-top:50px}";
  struct Case {
    std::string body;
    const char * pages, * at;
    const char * more = "";
  };
  for (const Case & k : std::vector<Case>{
           {block("i") + block("j", "break-before:page") + block("k", "break-before:page"), "3 of 400x400",
               "i 1:10,50+390x20 | j 2:20,0+380x20 | k 3:10,0+390x20"},
           {block("i") + block("j", "break-before:left"), "2 of 400x400", "i 1:10,50+390x20 | j 2:20,0+380x20"},
           // CSS 2's names of them (css-break-4, "Page Break Aliases")
           {block("i", "page-break-after:always") + block("j"), "2 of 400x400", "i 1:10,50+390x20 | j 2:20,0+380x20"},
           {block("i") + block("j", "page-break-before:left"), "2 of 400x400", "i 1:10,50+390x20 | j 2:20,0+380x20"},
           {block("i") + block("j", "break-before:right"), "3 of 400x400 300x200 400x400", "i 1:10,50+390x20 | j 3:10,0+390x20"},
           {block("i", "break-after:recto") + block("j"), "3 of 400x400 300x200 400x400", "i 1:10,50+390x20 | j 3:10,0+390x20"},
           {block("i") + block("j", "break-before:verso"), "2 of 400x400", "i 1:10,50+390x20 | j 2:20,0+380x20"},
           {block("i") + block("j", "break-before:page") + block("k", "break-before:left"), "4 of 400x400 300x200 400x400",
               "i 1:10,50+390x20 | j 2:20,0+380x20 | k 4:20,0+380x20"},
           // Nothing is before the first box, so its side is page 1's.
           {block("i", "break-before:left") + block("j", "break-before:page"), "2 of 400x400", "i 1:20,50+380x20 | j 2:10,0+390x20"},
           {block("i") + block("j", "break-before:page"), "2 of 400x400", "i 1:20,50+380x20 | j 2:10,0+390x20", "html{break-before:left}"},
           {block("i") + block("j", "break-before:page"), "2 of 400x400", "i 1:20,50+380x20 | j 2:10,0+390x20", "html{break-before:verso}"},
           {block("i") + block("j", "break-before:page"), "2 of 400x400", "i 1:20,50+380x20 | j 2:10,0+390x20", "html{direction:rtl}"},
           {block("i") + block("j", "break-before:recto"), "3 of 400x400 300x200 400x400", "i 1:20,50+380x20 | j 3:20,0+380x20", "html{direction:rtl}"},
           {"<div id=i style='width:20px'></div><div id=j style='width:20px;break-before:page'></div>", "2 of 400x400",
               "i 1:380,50+20x350 | j 2:380,0+20x400", "html{writing-mode:vertical-rl}"},
           {"<div id=i style='width:20px'></div><div id=j style='width:20px;break-before:page'></div>", "2 of 400x400",
               "i 1:10,50+20x350 | j 2:20,0+20x400", "html{writing-mode:vertical-lr}"},
           // The name of the page after the blank one, which has none itself.
           {block("i") + block("j", "page:a;break-before:right"), "3 of 400x400 300x200 400x400", "i 1:10,50+390x20 | j 3:90,0+310x20",
               "@page a{margin-left:90px;size:400px 400px}"},
           {block("i") + block("j", "break-after:left"), "1 of 400x400", "i 1:10,50+390x20 | j 1:10,70+390x20"},
       }) {
    Page p(k.body, sheet + k.more);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.body;
    EXPECT_EQ(sizes(all), k.pages) << k.more << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.more << k.body;
    for (size_t i = 0; i < all.pages.size(); i++) {
      EXPECT_EQ(all.pages[i].context.first, i == 0);
      EXPECT_EQ(all.pages[i].context.blank, glay_fragment_child_count(glay_layout_result_fragment(all.pages[i].result)) == 0) << k.body;
    }
  }
}

TEST(Page, ItsOrientationIsForDisplay) {
  Page p(block("i") + block("j", "page:a") + block("k", "page:b"), "@page a{page-orientation:rotate-left}@page b{page-orientation:rotate-right}");
  Context cx(p);
  Printed all = print(cx.c, 300, 400);
  ASSERT_EQ(all.pages.size(), 3u) << all.error;
  EXPECT_EQ(all.pages[0].rotation, 0);
  EXPECT_EQ(all.pages[1].rotation, -90);
  EXPECT_EQ(all.pages[2].rotation, 90);
  EXPECT_EQ(sizes(all), "3 of 300x400");
}

// "Computes to 6pt if marks has crop and to zero otherwise"; no more of it is seen than the sheet has room for.
TEST(Page, MarksAndBleedAreOfASheetLargerThanThePage) {
  struct Case {
    const char * sheet;
    double room;
    const char * want; // marks, bleed, the background's rectangle, and the marks' where they show
  };
  for (const Case & k : std::vector<Case>{
           {"", 0, " 0 0,0+300x200"},
           {"marks:crop", 0, "crop 0 0,0+300x200"},
           {"marks:crop", 30, "crop 8 -8,-8+316x216 -30,-30+360x260"},
           {"marks:cross", 30, "cross 0 0,0+300x200 -30,-30+360x260"},
           {"marks:cross crop;bleed:auto", 30, "crop cross 8 -8,-8+316x216 -30,-30+360x260"},
           {"marks:crop", 5, "crop 5 -5,-5+310x210"},
           {"bleed:2em;font-size:10px", 30, " 20 -20,-20+340x240"},
           {"bleed:12px;marks:none", 30, " 12 -12,-12+324x224"},
           {"bleed:-10px", 0, " -10 10,10+280x180"},
           {"marks:crop;bleed:-10px", 30, "crop -10 10,10+280x180 -30,-30+360x260"},
           {"marks:crop;bleed:-10px", 0, "crop -10 10,10+280x180"},
       }) {
    Page p(block("i"), std::string("@page{size:300px 200px;margin:10px;") + k.sheet + "}");
    Context cx(p);
    GLAY_Environment env = viewport(480, 288);
    GLAY_PageInput in{};
    GLAY_Page page{};
    GLAY_Error e{};
    in.size = sizeof in;
    page.size = sizeof page;
    in.number = 1;
    in.width = in.height = U(400);
    for (GLAY_Unit & room : in.sheet_room) {
      room = U(k.room);
    }
    ASSERT_EQ(glay_context_layout_page(cx.c, &in, &env, &page, &e), GLAY_OK) << said(e);
    const GLAY_PageSheet & sheet = glay_layout_result_outputs(page.result)->page_sheet;
    std::string got = std::string(sheet.crop ? sheet.cross ? "crop cross" : "crop" : sheet.cross ? "cross" : "") + " " + num(glay_unit_to_px(sheet.bleed[0]));
    GLAY_PaintList * list = nullptr;
    ASSERT_EQ(glay_context_paint_list(cx.c, page.result, &list, &e), GLAY_OK) << said(e);
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == GLAY_PAINT_PAGE_BACKGROUND || it->kind == GLAY_PAINT_PAGE_MARKS) {
        got += " " + num(glay_unit_to_px(it->rect.x)) + "," + num(glay_unit_to_px(it->rect.y)) + "+" + num(glay_unit_to_px(it->rect.width)) + "x" +
            num(glay_unit_to_px(it->rect.height));
        EXPECT_TRUE(it->kind != GLAY_PAINT_PAGE_MARKS || i + 1 == glay_paint_list_count(list)) << k.sheet;
      }
    }
    EXPECT_EQ(got, k.want) << k.sheet << " " << k.room;
    glay_paint_list_destroy(list);
    // The page is the same after nothing, and another on another sheet.
    GLAY_Page again{};
    again.size = sizeof again;
    in.was = &page;
    ASSERT_EQ(glay_context_layout_page(cx.c, &in, &env, &again, &e), GLAY_OK) << said(e);
    EXPECT_TRUE(again.stands);
    glay_page_release(&again);
    in.sheet_room[3] = U(k.room + 1);
    ASSERT_EQ(glay_context_layout_page(cx.c, &in, &env, &again, &e), GLAY_OK) << said(e);
    EXPECT_FALSE(again.stands);
    glay_page_release(&again);
    glay_page_release(&page);
  }
}

// The page's fragment is its box's, with the page area where its margins, border and padding leave it.
TEST(Page, ItsFragmentIsThePageBoxs) {
  Page p(block("i"), "@page{margin:10px;padding:1px 2px 3px 4px;border:5px solid}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 1u) << all.error;
  const GLAY_Fragment * f = glay_layout_result_fragment(all.pages[0].result);
  EXPECT_EQ(glay_box_pseudo(glay_fragment_box(f)), GLAY_PSEUDO_PAGE);
  EXPECT_EQ(glay_box_node(glay_fragment_box(f)), p.el("html"));
  ASSERT_EQ(glay_fragment_child_count(f), 1u);
  EXPECT_EQ(num(glay_unit_to_px(glay_fragment_child_offset(f, 0).inline_offset)), "19");
  EXPECT_EQ(num(glay_unit_to_px(glay_fragment_child_offset(f, 0).block_offset)), "16");
}

// A document without a box, or without a root's, has one page.
TEST(Page, AnEmptyDocumentHasOnePage) {
  for (const char * sheet : {"", "html{display:none}", "body{display:none}"}) {
    Page p("", std::string(sheet) + "@page{margin:10px}");
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << sheet;
    EXPECT_EQ(sizes(all), "1 of 400x400") << sheet;
  }
}

// A spread ends with a recto page: `hyphenate-limit-last: spread` keeps a hyphen from its end, and `page` from that of any page.
TEST(Page, ASpreadEndsWithARectoPage) {
  struct Case {
    const char * limit, * first;
    size_t pages;
  };
  for (const Case & k : {Case{"none", "right", 2}, Case{"spread", "right", 3}, Case{"spread", "left", 2}, Case{"page", "right", 3},
           Case{"page", "left", 3}}) {
    Page p("<div>aa bb\xC2\xAD" "cc dd</div>", std::string("html{break-before:") + k.first + "}div{font:20px/1 Ahem;orphans:1;widows:1;hyphenate-limit-last:" +
            k.limit + "}@page{size:120px 20px}");
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "");
    EXPECT_EQ(all.pages.size(), k.pages) << k.limit << " " << k.first;
  }
}

// A page laid out again is the same, and a token from before a change is refused.
TEST(Page, ATokenIsOfTheDocumentAsItIs) {
  Page p(block("i", "", "900px"), "@page{margin:10px}");
  Context cx(p);
  Printed all = print(cx.c), again = print(cx.c);
  ASSERT_EQ(all.pages.size(), 3u) << all.error;
  EXPECT_EQ(placed(p, all), placed(p, again));
  EXPECT_EQ(glay_fragment_box(glay_layout_result_fragment(all.pages[1].result)), glay_fragment_box(glay_layout_result_fragment(again.pages[1].result)));
  const GLAY_Change change = {p.el("#i"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  GLAY_Environment env = viewport(480, 288);
  GLAY_PageInput in{};
  GLAY_Page page{};
  GLAY_Error e{};
  in.size = sizeof in;
  page.size = sizeof page;
  in.number = 2;
  in.width = in.height = U(400);
  in.after = all.pages[0].next;
  EXPECT_EQ(glay_context_layout_page(cx.c, &in, &env, &page, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "after");
  EXPECT_EQ(page.result, nullptr);
  EXPECT_EQ(sizes(print(cx.c)), "3 of 400x400");
}

// "The edges of the page area on the first page establish the rectangle that is the initial containing block of the document" (CSS Paged
// Media 3, 3), which viewport units are of (CSS Values 4): on every page, whatever its own size. Chromium 159 gives each of these (the last two were not asked);
// Firefox 162 has the area of the printer's page, whatever the rules for pages say, which is not the text.
TEST(Page, ViewportUnitsAreOfTheFirstPagesArea) {
  const std::string half = "<div id=i style='width:50vw;height:20vh'></div>", other = "<div id=j style='width:50vw;height:20vh;break-before:page'></div>";
  struct Case {
    const char * sheet;
    std::string body;
    const char * pages, * at;
  };
  for (const Case & k : std::vector<Case>{
           {"", half, "1 of 400x400", "i 1:0,0+200x80"},
           {"@page{margin:50px}", half, "1 of 400x400", "i 1:50,50+150x60"},
           {"@page{margin:50px;padding:10px;border:5px solid}", half, "1 of 400x400", "i 1:65,65+135x54"},
           {"@page{size:600px 200px;margin:20px}", half, "1 of 600x200", "i 1:20,20+280x32"},
           {"@page{width:200px;height:100px}", half, "1 of 200x100", "i 1:0,0+100x20"},
           {"@page :first{size:600px 200px}", half + other, "2 of 600x200 400x400", "i 1:0,0+300x40 | j 2:0,0+300x40"},
           {"@page{margin:50px}@page :first{margin:100px}", half + other, "2 of 400x400", "i 1:100,100+100x40 | j 2:50,50+100x40"},
           {"@page a{size:600px 200px}", half + "<div id=j style='page:a;width:50vw;height:20vh'></div>", "2 of 400x400 600x200",
               "i 1:0,0+200x80 | j 2:0,0+200x80"},
           // The name of page 1 is that of what begins on it.
           {"@page a{size:600px 200px}", "<div style='page:a'>" + half + "</div><div id=j style='width:50vw;height:20vh'></div>", "2 of 600x200 400x400",
               "i 1:0,0+300x40 | j 2:0,0+300x40"},
           {"@page{margin:50px}", "<div id=i style='width:50svw;height:20lvh'></div>", "1 of 400x400", "i 1:50,50+150x60"},
           {"@page{margin:50px}", "<div id=i style='width:50dvw;height:20dvh'></div>", "1 of 400x400", "i 1:50,50+150x60"},
           {"html{writing-mode:vertical-rl}@page{size:400px 200px;margin:20px}", "<div id=i style='inline-size:50vi;block-size:20vb'></div>",
               "1 of 400x200", "i 1:308,20+72x80"},
           {"@page{margin:50px}", "<div id=i style='font-size:10vw;width:2em;height:20px'></div>", "1 of 400x400", "i 1:50,50+60x20"},
           // So is the room of an orthogonal flow (CSS Writing Modes 4, 7.3.1), here 8 letters and the 7 spaces between them.
           {"@page{margin:50px}#i{font:20px/1 Ahem;writing-mode:vertical-rl}",
               "<div id=i>X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X X</div>", "1 of 400x400", "i 1:50,50+100x300"},
           {"html{font-size:10vw}@page{margin:50px}", "<div id=i style='width:2rem;height:1em'></div>", "1 of 400x400", "i 1:50,50+60x30"},
       }) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(sizes(all), k.pages) << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
  }
}

// The size a caller gives, and what viewport units are of, are in CSS px; what is laid out is in device px.
TEST(Page, ItIsLaidOutInDevicePixels) {
  struct Case {
    double ratio;
    const char * sheet, * pages, * at;
  };
  for (const Case & k : std::vector<Case>{
           {2, "@page{size:300px 200px;margin:10px}", "1 of 600x400", "i 1:20,20+280x180"},
           {1.5, "@page{margin:10vw}", "1 of 600x600", "i 1:60,60+240x240"},
           {1.25, "@page{size:letter}", "1 of 1020x1320", "i 1:0,0+510x660"},
           {1.25, "@page{size:50vw 25vh}", "1 of 250x125", "i 1:0,0+125x62.5"},
       }) {
    const AtRatio at(k.ratio);
    Page p("<div id=i style='width:50vw;height:50vh'></div>", k.sheet);
    Context cx(p);
    const Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(sizes(all), k.pages) << k.sheet;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet;
  }
}

// The size is found again with each layout, and what is laid out after it changed is what a new document gives.
TEST(Page, ViewportUnitsFollowTheFirstPage) {
  const std::string body = "<div id=i style='width:50vw;height:20vh'></div><div id=j style='width:50vw;height:120vh'></div>";
  const char * sheet = "html{font-size:5vw}@page{margin:1rem}";
  Page p(body, sheet), q(body, sheet);
  Context one(p), two(p), other(q);
  // Two contexts over one document take turns, each with pages of its own size.
  for (int turn = 0; turn < 2; turn++) {
    for (GLAY_Context * c : {one.c, other.c}) {
      const Page & of = c == one.c ? p : q;
      EXPECT_EQ(placed(of, print(c, 400, 400)), "i 1:20,20+180x72 | j 1:20,92+180x288 2:20,20+180x144");
    }
    EXPECT_EQ(placed(p, print(two.c, 200, 100)), "i 1:10,10+90x16 | j 1:10,26+90x64 2:10,10+90x32");
  }
  // And with a layout in a viewport, whose units are the document's own (1280 by 800).
  GLAY_Environment env = viewport(480, 288);
  GLAY_LayoutResult * r = nullptr;
  ASSERT_EQ(glay_context_layout(one.c, &env, &r, nullptr), GLAY_OK);
  Printed screen;
  GLAY_Page page{};
  page.result = r;
  screen.pages.push_back(page);
  EXPECT_EQ(placed(p, screen), "i 1:0,0+640x160 | j 1:0,160+640x960");
  EXPECT_EQ(placed(p, print(one.c, 400, 400)), "i 1:20,20+180x72 | j 1:20,92+180x288 2:20,20+180x144");
  // A change that moves the area of page 1.
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("html"), nullptr, nullptr, "style", "font-size:50px", 14), GMARK_TREE_OK);
  p.sync();
  const GLAY_Change change = {p.el("html"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(one.c, &change, 1, nullptr), GLAY_OK);
  EXPECT_EQ(placed(p, print(one.c, 400, 400)), "i 1:50,50+150x60 | j 1:50,110+150x240 2:50,50+150x120");
}

// After a change of style on the first of many pages, the pages from the one that begins where it did and has nothing changed after it stand.
TEST(Page, ARelayoutEndsWhereTheBreaksFallAsBefore) {
  std::string body, sheet;
  for (int i = 0; i < 1000; i++) {
    body += "<div class=l id=l" + std::to_string(i) + "><p></p></div>";
  }
  struct Case {
    const char * what, * changed, * style; // the element that changes, and its new style
    size_t laid;                           // how many pages are laid out for it
    const char * end = "";
  };
  for (const Case & k : std::vector<Case>{
           {"nothing", nullptr, "", 0},
           {"a color, no break moves", "#l1", "color:red", 1},
           {"a height made up for by a margin", "#l1", "height:60px;margin-bottom:20px", 1},
           {"on page 101", "#l500", "color:red", 101},
           {"on the last page", "#l999", "color:red", 200},
           {"every later break moves", "#l1", "height:10px", 200},
           {"until a forced break", "#l1", "height:70px", 100, "#l500{break-before:page}"},
           {"the body, which holds them all", "body", "color:red", 200},
           {"a box whose width is that of what is in it", "#l1", "width:300px", 200, "body{width:fit-content}.l{min-width:50px}"},
       }) {
    Page p(body, std::string("p{margin:0}.l{height:80px}") + k.end);
    Context cx(p);
    Printed was = print(cx.c, 400, 400, 1000);
    ASSERT_EQ(was.error, "") << k.what;
    ASSERT_EQ(was.pages.size(), 200u) << k.what;
    if (k.changed) {
      ASSERT_EQ(gmark_tree_element_set_attribute(p.el(k.changed), nullptr, nullptr, "style", k.style, std::strlen(k.style)), GMARK_TREE_OK);
      p.sync();
      const GLAY_Change change = {p.el(k.changed), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    }
    size_t laid = 0;
    Printed now = print(cx.c, 400, 400, 1000, &was);
    for (const GLAY_Page & page : now.pages) {
      laid += !page.stands;
    }
    EXPECT_EQ(now.error, "") << k.what;
    EXPECT_EQ(laid, k.laid) << k.what;
    // What stands is what a layout from nothing gives.
    Context fresh(p);
    Printed all = print(fresh.c, 400, 400, 1000);
    ASSERT_EQ(now.pages.size(), all.pages.size()) << k.what;
    for (size_t i = 0; i < all.pages.size(); i++) {
      EXPECT_EQ(flat(now.pages[i]), flat(all.pages[i])) << k.what << " page " << i + 1;
    }
  }
}

// A grid that breaks lets go of what its items had before their fragment: a change of one is laid as from nothing.
TEST(Page, AGridItemThatChangedIsLaidAsFromNothing) {
  std::string body;
  for (int i = 0; i < 40; i++) {
    body += "<div class=g id=g" + std::to_string(i) + "><p>aa bb</p><p id=t" + std::to_string(i) + ">cc</p></div>";
  }
  Page p(body, "p{margin:0}.g{display:grid;break-inside:avoid;grid-template-columns:1fr 1fr}main{columns:2}");
  Context cx(p);
  for (const char * id : {"#t2", "#t39", "#t7"}) {
    Printed was = print(cx.c);
    ASSERT_EQ(was.error, "") << id;
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el(id), nullptr, nullptr, "style", "height:90px", 11), GMARK_TREE_OK);
    p.sync();
    const GLAY_Change change = {p.el(id), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    Printed now = print(cx.c, 400, 400, 40, &was);
    ASSERT_EQ(now.error, "") << id;
    Context fresh(p);
    Printed all = print(fresh.c);
    ASSERT_EQ(now.pages.size(), all.pages.size()) << id;
    for (size_t i = 0; i < all.pages.size(); i++) {
      EXPECT_EQ(flat(now.pages[i]), flat(all.pages[i])) << id << " page " << i + 1;
    }
  }
}

// Floats that wait for a later page are one token, of the first of them: a change of another counts too.
TEST(Page, ARelayoutReachesTheFloatsThatWait) {
  std::string body;
  for (int i = 0; i < 12; i++) {
    body += "<div class=f id=f" + std::to_string(i) + "></div>";
  }
  Page p(body, ".f{float:left;width:100%;height:300px;break-inside:avoid}");
  Context cx(p);
  Printed was = print(cx.c);
  ASSERT_EQ(was.error, "");
  ASSERT_EQ(was.pages.size(), 12u);
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#f8"), nullptr, nullptr, "style", "height:200px", 12), GMARK_TREE_OK);
  p.sync();
  const GLAY_Change change = {p.el("#f8"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  Printed now = print(cx.c, 400, 400, 40, &was);
  ASSERT_EQ(now.error, "");
  ASSERT_EQ(now.pages.size(), 12u);
  for (size_t i = 0; i < now.pages.size(); i++) {
    EXPECT_EQ(now.pages[i].stands, i > 8) << "page " << i + 1;
  }
  Context fresh(p);
  Printed all = print(fresh.c);
  ASSERT_EQ(all.pages.size(), 12u);
  for (size_t i = 0; i < all.pages.size(); i++) {
    EXPECT_EQ(flat(now.pages[i]), flat(all.pages[i])) << "page " << i + 1;
  }
}

// Nor does a page stand that would be of another size, or has another style: the document is as it was.
TEST(Page, ARelayoutHasThePagesOwnChanges) {
  for (bool sheet : {false, true}) {
    Page p(block("i", "", "500px"), "@page{margin:10px}");
    Context cx(p);
    Printed was = print(cx.c);
    EXPECT_EQ(placed(p, was), "i 1:10,10+380x380 2:10,10+380x120");
    Printed same = print(cx.c, 400, 400, 40, &was);
    EXPECT_TRUE(same.pages[0].stands && same.pages[1].stands);
    if (sheet) {
      const std::string text = "html,body{margin:0;padding:0}@page{margin:20px}";
      ASSERT_EQ(gmark_tree_node_set_data(gmark_tree_node_first_child(p.el("style")), text.data(), text.size()), GMARK_TREE_OK);
      p.sync();
    }
    Printed now = print(cx.c, sheet ? 400 : 300, 400, 40, &same);
    EXPECT_EQ(now.error, "");
    EXPECT_FALSE(now.pages[0].stands);
    EXPECT_EQ(placed(p, now), sheet ? "i 1:20,20+360x360 2:20,20+360x140" : "i 1:10,10+280x380 2:10,10+280x120");
  }
  // What changes on the second page alone, where the document begins on it as before.
  for (bool sheet : {false, true}) {
    Page p(block("i", "", "500px"), "@page{margin:10px}");
    Context cx(p);
    Printed was = print(cx.c);
    if (sheet) {
      const std::string text = "html,body{margin:0;padding:0}@page{margin:10px}@page :left{margin:20px}";
      ASSERT_EQ(gmark_tree_node_set_data(gmark_tree_node_first_child(p.el("style")), text.data(), text.size()), GMARK_TREE_OK);
      p.sync();
    }
    Printed now = print(cx.c, 400, 400, 40, &was, sheet ? 0 : 300);
    ASSERT_EQ(now.error, "");
    EXPECT_FALSE(now.pages[1].stands);
    EXPECT_EQ(placed(p, now), sheet ? "i 1:10,10+380x380 2:20,20+360x120" : "i 1:10,10+380x380 2:10,10+280x120");
  }
}

// The page's background, the canvas over the page's border box, the page's borders, then the document (CSS Paged Media 3, "Page Backgrounds
// and Painting Order"). A blank page has all but the document, which is drawn under a clip at the page area.
TEST(Page, ItsPaintOrder) {
  Page p(block("i") + block("j", "break-before:right"), "html{opacity:.5}@page{margin:30px 20px;border:5px solid;padding:7px;background:red}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 3u) << all.error;
  for (size_t k = 0; k < 3; k++) {
    GLAY_PaintList * list = nullptr;
    ASSERT_EQ(glay_context_paint_list(cx.c, all.pages[k].result, &list, nullptr), GLAY_OK);
    std::string order;
    int depth = 0;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      depth += (it->kind == GLAY_PAINT_CONTEXT_BEGIN) - (it->kind == GLAY_PAINT_CONTEXT_END);
      EXPECT_TRUE(depth == 0 || (it->kind != GLAY_PAINT_CANVAS && it->kind != GLAY_PAINT_PAGE_BORDERS)) << "the root element's group holds the page's";
      const bool own = glay_box_pseudo(it->box) == GLAY_PSEUDO_PAGE;
      const std::string at = num(glay_unit_to_px(it->rect.x)) + "," + num(glay_unit_to_px(it->rect.y)) + "+" + num(glay_unit_to_px(it->rect.width)) +
          "x" + num(glay_unit_to_px(it->rect.height));
      const void * node = glay_box_node(it->box);
      switch (it->kind) {
        case GLAY_PAINT_PAGE_BACKGROUND: order += (own ? "page " : "? ") + at; break;
        case GLAY_PAINT_CANVAS: order += (own ? " | ? " : " | canvas ") + at; break;
        case GLAY_PAINT_PAGE_BORDERS: order += (own ? " | borders " : " | ? ") + at; break;
        case GLAY_PAINT_DECORATIONS:
          order += node == p.el("#i") ? " | i " + at : node == p.el("#j") ? " | j " + at : "";
          for (size_t n = it->node; n; n = glay_paint_list_node(list, n)->parent) {
            const GLAY_PaintNode * c = glay_paint_list_node(list, n);
            if (c->kind == GLAY_PAINT_NODE_CLIP && c->clip_x && c->clip_y && (node == p.el("#i") || node == p.el("#j"))) {
              order += " in " + num(glay_unit_to_px(c->rect.x)) + "," + num(glay_unit_to_px(c->rect.y)) + "+" + num(glay_unit_to_px(c->rect.width)) + "x" +
                  num(glay_unit_to_px(c->rect.height));
            }
          }
          break;
        default: break;
      }
    }
    glay_paint_list_destroy(list);
    EXPECT_EQ(order, std::string("page 0,0+400x400 | canvas 20,30+360x340 | borders 20,30+360x340") +
            (k == 0 ? " | i 32,42+336x20 in 32,42+336x316" : k == 2 ? " | j 32,42+336x20 in 32,42+336x316" : "")) << k;
  }
}

// Each page is a layout of its own; an index of them all puts a divided box together again, and one of a page alone has what is there.
TEST(Page, AnIndexOfAllPagesPutsABoxTogether) {
  Page p(block("i", "border:5px solid", "900px") + "<table id=t style='border-spacing:0;height:600px'><thead id=h style='break-inside:avoid'><tr><td style='padding:0;height:20px'></td></tr></thead>"
          "<tbody><tr><td></td></tr><tr><td style='padding:0;height:300px'></td></tr></tbody></table>", "@page{margin:10px}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.error, "");
  std::vector<const GLAY_LayoutResult *> results;
  std::map<const void *, std::vector<const GLAY_Fragment *>> of;
  for (const GLAY_Page & page : all.pages) {
    results.push_back(page.result);
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(page.result)};
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      if (glay_fragment_box(f)) {
        of[glay_box_node(glay_fragment_box(f))].push_back(f);
      }
      for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
  }
  GLAY_FragmentIndex * x = nullptr;
  ASSERT_EQ(glay_fragment_index_create_pages(nullptr, results.data(), results.size(), &x, nullptr), GLAY_OK);
  const auto said_of = [&](const GLAY_FragmentIndex * index, const GLAY_Fragment * f) {
    GLAY_FragmentIndexEntry at;
    EXPECT_TRUE(glay_fragment_index_find(index, f, &at));
    return std::to_string(at.index) + "/" + std::to_string(at.count) + " " + num(glay_unit_to_px(at.before)) + "/" + num(glay_unit_to_px(at.whole)) +
        (at.start_broken ? " s" : "") + (at.end_broken ? " e" : "") + (at.copy ? " copy " + std::to_string(at.copy) : "");
  };
  const std::vector<const GLAY_Fragment *> & i = of[p.el("#i")];
  ASSERT_EQ(i.size(), 3u);
  const char * const want[3] = {"0/3 0/910 e", "1/3 380/910 s e", "2/3 760/910 s"};
  const char * const alone[3] = {"0/1 0/380 e", "0/1 0/380 s e", "0/1 0/150 s"};
  for (size_t k = 0; k < 3; k++) {
    GLAY_FragmentIndex * one = nullptr;
    GLAY_FragmentIndexEntry at;
    ASSERT_EQ(glay_fragment_index_create(nullptr, results[k], &one, nullptr), GLAY_OK);
    EXPECT_EQ(said_of(x, i[k]), want[k]);
    EXPECT_EQ(said_of(one, i[k]), alone[k]);
    ASSERT_TRUE(glay_fragment_index_find(x, i[k], &at));
    EXPECT_EQ(at.fragmentainer, glay_layout_result_fragment(results[k])) << k;
    glay_fragment_index_destroy(one);
  }
  // A header that a later page repeats is a copy there, as in columns.
  const std::vector<const GLAY_Fragment *> & h = of[p.el("#h")];
  ASSERT_GT(h.size(), 1u);
  EXPECT_EQ(said_of(x, h[0]), "0/1 0/20");
  EXPECT_EQ(said_of(x, h[1]), "0/1 0/20 copy 1");
  glay_fragment_index_destroy(x);
  results[1] = nullptr;
  EXPECT_EQ(glay_fragment_index_create_pages(nullptr, results.data(), results.size(), &x, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(x, nullptr);
  EXPECT_EQ(glay_fragment_index_create_pages(nullptr, results.data(), 0, &x, nullptr), GLAY_ERR_INVALID);
}

// A layout that is not in pages is the same before and after one that is.
TEST(Page, TheViewportsLayoutIsLeftAlone) {
  Page p(block("i", "", "900px"), "@page{margin:10px}");
  Context cx(p);
  GLAY_Environment env = viewport(480, 288);
  std::string was;
  for (int i = 0; i < 2; i++) {
    GLAY_LayoutResult * r = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &r, nullptr), GLAY_OK);
    Printed one;
    GLAY_Page page{};
    page.result = r;
    one.pages.push_back(page);
    const std::string now = placed(p, one);
    EXPECT_EQ(now, "i 1:0,0+480x900");
    EXPECT_EQ(print(cx.c).pages.size(), 3u);
  }
}

// The entry holds its caller to the contract it documents.
TEST(Page, TheEntryChecksItsInput) {
  Page p(block("i", "", "900px"));
  GLAY_StyledTree bare = *p.t();
  EXPECT_TRUE(glay_styled_tree_has(&bare, GLAY_STYLED_CB_PAGE_STYLE));
  EXPECT_TRUE(glay_styled_tree_has(&bare, GLAY_STYLED_CB_PAGE_DESCRIPTOR));
  Context cx(p);
  bare.page_style = nullptr;
  p.tree = &bare;
  Context plain(p);
  GLAY_Environment env = viewport();
  GLAY_PageInput in{};
  GLAY_Page page{};
  in.size = sizeof in;
  page.size = sizeof page;
  in.number = 1;
  in.width = U(600);
  in.height = U(800);
  auto fails = [&](GLAY_Context * c, const GLAY_PageInput & input, GLAY_Result want) {
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout_page(c, &input, &env, &page, &e), want);
    EXPECT_EQ(page.result, nullptr);
    return std::string(e.field ? e.field : "");
  };
  EXPECT_EQ(fails(plain.c, in, GLAY_ERR_UNSUPPORTED), "page_style");
  in.safe_inset[2] = U(-1);
  EXPECT_EQ(fails(cx.c, in, GLAY_ERR_INVALID), "safe_inset");
  in.safe_inset[2] = U(0);
  in.sheet_room[1] = U(-1);
  EXPECT_EQ(fails(cx.c, in, GLAY_ERR_INVALID), "sheet_room");
  in.sheet_room[1] = U(0);
  EXPECT_EQ(fails(nullptr, in, GLAY_ERR_INVALID), "context");
  GLAY_PageInput bad = in;
  bad.size = 1;
  EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "size");
  bad = in;
  bad.width = glay_unit_zero();
  EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "width");
  bad = in;
  bad.height = glay_unit_from_raw(-1, nullptr);
  EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "height");
  for (uint32_t number : {0u, 2u}) {
    bad = in;
    bad.number = number;
    EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "number") << number << " without a token";
  }
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout_page(cx.c, nullptr, &env, &page, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "input");
  EXPECT_EQ(glay_context_layout_page(cx.c, &in, nullptr, &page, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "environment");
  EXPECT_EQ(glay_context_layout_page(cx.c, &in, &env, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "out");
  EXPECT_TRUE(glay_context_pages_settled(cx.c));
  glay_page_release(&page);
  glay_page_release(nullptr);
}

TEST(Page, ThePagesOfADocumentAreLimited) {
  Page p(block("i", "", "5000px"));
  GLAY_ContextOptions o = glay_context_options_default();
  GLAY_Limits limits{};
  GLAY_Context * c = nullptr;
  limits.max_pages = 3;
  o.limits = &limits;
  o.tree = p.t();
  o.registry = registry();
  o.strict = true;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  {
    Printed all = print(c);
    EXPECT_EQ(all.pages.size(), 3u);
    EXPECT_EQ(all.error, "max_pages: The document has more pages than the limit");
  }
  glay_context_destroy(c);
}

// A root element that floats breaks as any other, at its side on each page.
TEST(Page, ARootThatFloatsGoesOn) {
  Page p("<div id=i style='width:100px;height:500px'></div>", "html{float:right}");
  Context cx(p);
  EXPECT_EQ(placed(p, print(cx.c)), "i 1:300,0+100x400 2:300,0+100x100");
}

// A positioned box of a box that pages divide is on the pages its place is on.
TEST(Page, APositionedBoxIsWhereItsContainingBlockHasIt) {
  Page p("<div style='position:relative;height:900px'><div id=i style='position:absolute;top:350px;width:50px;height:100px'></div>"
         "<div id=j style='position:absolute;bottom:0;width:50px;height:20px'></div></div>" + block("k"));
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(placed(p, all), "i 1:0,350+50x50 2:0,0+50x50 | j 3:0,80+50x20 | k 3:0,100+400x20");
  // Laid out again where nothing changed, the pages are what they were, those that such a box goes on to among them.
  Printed same = print(cx.c, 400, 400, 40, &all);
  EXPECT_EQ(placed(p, same), placed(p, all));
}

// One that begins above its containing block's first page's area is on the page before, and goes on from there.
TEST(Page, APositionedBoxAboveItsContainingBlockIsOnThePageBefore) {
  Page p("<div style='height:20px'></div><div style='position:relative;height:50px;break-before:page'><div id=i style='position:absolute;top:-30px;width:50px;height:40px'></div></div>" + block("k"));
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(placed(p, all), "i 1:0,370+50x30 2:0,0+50x10 | k 2:0,50+400x20");
  Printed same = print(cx.c, 400, 400, 40, &all);
  EXPECT_EQ(placed(p, same), placed(p, all));
}

// One in an atomic inline breaks at its containing block's pages, not with the inline that holds it, which no page divides.
TEST(Page, APositionedBoxInAnAtomicInlineHasPageNames) {
  const std::string head = "<div style='position:relative'><b style='display:inline-block'>X<i style='position:absolute;top:0;width:50px'>", tail = "</i></b></div>";
  Page two(head + block("i", "page:a") + block("j", "page:b") + tail), one(head + block("i", "page:a") + block("j", "page:a") + tail);
  Context c2(two), c1(one);
  EXPECT_EQ(placed(two, print(c2.c)), "i 1:16,0+50x20 | j 2:16,0+50x20");
  EXPECT_EQ(placed(one, print(c1.c)), "i 1:16,0+50x20 | j 1:16,20+50x20");
}

// `at`: what the page areas show.
struct PositionedCase {
  const char * what, * sheet, * body;
  size_t pages;
  const char * at;
};

static void expect(const PositionedCase & k) {
  Page p(k.body, std::string("html,body{margin:0}s{display:block;height:20px}") + k.sheet);
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "") << k.what;
  EXPECT_EQ(all.pages.size(), k.pages) << k.what;
  EXPECT_EQ(placed(p, all, true), k.at) << k.what;
}

// "Positioned relative to its containing block ignoring any fragmentation breaks (as if the flow were continuous)" (CSS Positioned Layout 3,
// "Fragmenting Absolutely-positioned Elements"): the page areas are put end to end, and the initial containing block, as large as the first, is
// at their start. Both browsers, but where a name of a page is in the box: "a page break is forced between the two boxes" (CSS Paged Media
// 3, 7.1), as in Chromium; Firefox takes no names there. What is in it and fixed is where its static position is.
TEST(Page, TheInitialContainingBlockIsTheFirstPagesArea) {
  for (const PositionedCase & k : std::vector<PositionedCase>{
           {"top 0, first in 3 pages", "",
               "<div id=a style='position:absolute;width:50px;top:0;height:20px'></div><s id=t style='height:1000px'></s>",
               3, "a 1:0,0+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"top 0, last of 3 pages", "",
               "<s id=t style='height:1000px'></s><div id=a style='position:absolute;width:50px;top:0;height:20px'></div>",
               3, "a 1:0,0+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"top auto, last of 3 pages", "",
               "<s id=t style='height:1000px'></s><div id=a style='position:absolute;width:50px;height:20px'></div>",
               3, "a 3:0,200+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"top 500px of 3 pages, last", "",
               "<s id=t style='height:1000px'></s><div id=a style='position:absolute;width:50px;top:500px;height:20px'></div>",
               3, "a 2:0,100+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"top 1050px of 3 pages, last", "",
               "<s id=t style='height:1000px'></s><div id=a style='position:absolute;width:50px;top:1050px;height:20px'></div>",
               3, "a 3:0,250+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"top 1050px of 3 pages, first", "",
               "<div id=a style='position:absolute;width:50px;top:1050px;height:20px'></div><s id=t style='height:1000px'></s>",
               3, "a 3:0,250+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"bottom 0 of 3 pages", "",
               "<div id=a style='position:absolute;width:50px;bottom:0;height:20px'></div><s id=t style='height:1000px'></s>",
               3, "a 1:0,380+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"bottom -500px of 3 pages", "",
               "<div id=a style='position:absolute;width:50px;bottom:-500px;height:20px'></div><s id=t style='height:1000px'></s>",
               3, "a 3:0,80+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"height 100%", "",
               "<div id=a style='position:absolute;width:50px;top:0;height:100%'></div><s id=t style='height:1000px'></s>",
               3, "a 1:0,0+50x400 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"top 150%, one page of content", "",
               "<div id=a style='position:absolute;width:50px;top:150%;height:20px'></div><s id=t style='height:100px'></s>",
               2, "a 2:0,200+50x20 | t 1:0,0+400x100"},
           {"top 1050px, one page of content", "",
               "<div id=a style='position:absolute;width:50px;top:1050px;height:20px'></div><s id=t style='height:100px'></s>",
               3, "a 3:0,250+50x20 | t 1:0,0+400x100"},
           {"two boxes past the end", "",
               "<div id=a style='position:absolute;width:50px;top:1050px;height:20px'></div><div id=b style='position:absolute;width:50px;top:1700px;height:20px'></div><s id=t style='height:100px'></s>",
               5, "a 3:0,250+50x20 | b 5:0,100+50x20 | t 1:0,0+400x100"},
           {"900 high, one page of content", "",
               "<div id=a style='position:absolute;width:50px;top:0;height:900px'></div><s id=t style='height:100px'></s>",
               3, "a 1:0,0+50x400 2:0,0+50x400 3:0,0+50x100 | t 1:0,0+400x100"},
           {"900 high, holds blocks", "",
               "<div id=a style='position:absolute;width:50px;top:0'><s id=i style='height:300px'></s><s id=j style='height:300px'></s><s id=k style='height:300px'></s></div><s id=t style='height:100px'></s>",
               3, "a 1:0,0+50x400 2:0,0+50x400 3:0,0+50x100 | i 1:0,0+50x300 | j 1:0,300+50x100 2:0,0+50x200 | k 2:0,200+50x200 3:0,0+50x100 | t 1:0,0+400x100"},
           {"a break in it", "",
               "<div id=a style='position:absolute;width:50px;top:0'><s id=i></s><s id=j style='break-before:page'></s><s id=k style='break-before:page'></s></div><s id=t style='height:100px'></s>",
               3, "a 1:0,0+50x400 2:0,0+50x400 3:0,0+50x20 | i 1:0,0+50x20 | j 2:0,0+50x20 | k 3:0,0+50x20 | t 1:0,0+400x100"},
           {"page names in it", "@page a{margin-left:10px}@page b{margin-left:20px}@page c{margin-left:30px}@page d{margin-left:40px}",
               "<div id=a style='position:absolute;width:50px;top:0'><s id=i style='page:a'></s><s id=j style='page:b'></s></div><s id=t style='height:100px'></s>",
               2, "a 1:0,0+50x400 2:0,0+50x20 | i 1:0,0+50x20 | j 2:0,0+50x20 | t 1:0,0+400x100"},
           {"fills the end: top 380px, 40 high whole", "",
               "<div id=a style='position:absolute;width:50px;top:380px;height:40px;contain:size'></div><s id=t style='height:100px'></s>",
               2, "a 1:0,380+50x20 2:0,0+50x20 | t 1:0,0+400x100"},
           {"the same, divides", "",
               "<div id=a style='position:absolute;width:50px;top:380px;height:40px'></div><s id=t style='height:100px'></s>",
               2, "a 1:0,380+50x20 2:0,0+50x20 | t 1:0,0+400x100"},
           {"static after a forced break", "",
               "<s id=t style='height:100px'></s><s id=j style='break-before:page'></s><div id=a style='position:absolute;width:50px;height:20px'></div>",
               2, "a 2:0,20+50x20 | j 2:0,0+400x20 | t 1:0,0+400x100"},
           {"static at a break that is forced after it", "",
               "<s id=t style='height:100px'></s><div id=a style='position:absolute;width:50px;height:20px'></div><s id=j style='break-before:page'></s>",
               2, "a 1:0,100+50x20 | j 2:0,0+400x20 | t 1:0,0+400x100"},
           {"top -50px on page 1", "",
               "<div id=a style='position:absolute;width:50px;top:-50px;height:100px'></div><s id=t style='height:100px'></s>",
               1, "a 1:0,0+50x50 | t 1:0,0+400x100"},
           {"static on page 2, margin-top -50px", "",
               "<s id=t style='height:400px'></s><div id=a style='position:absolute;width:50px;height:100px;margin-top:-50px'></div><s id=j style='height:100px'></s>",
               2, "a 1:0,350+50x50 2:0,0+50x50 | j 2:0,0+400x100 | t 1:0,0+400x400"},
           {"fixed in an absolute one that is on page 2", "",
               "<div id=b style='position:absolute;width:50px;top:500px;height:20px'><div id=a style='position:fixed;width:50px;height:20px'></div></div><s id=t style='height:700px'></s>",
               2, "a 2:0,100+50x20 | b 2:0,100+50x20 | t 1:0,0+400x400 2:0,0+400x300"},
           {"root absolute, 900 high", "html{margin:0;position:absolute;width:100px}body{margin:0}",
               "<s id=t style='height:900px'></s>",
               3, "t 1:0,0+100x400 2:0,0+100x400 3:0,0+100x100"},
           {"root absolute, top 500px", "html{margin:0;position:absolute;width:100px;top:500px}body{margin:0}",
               "<s id=t style='height:100px'></s>",
               2, "t 2:0,100+100x100"},
           {"a in an absolute box on page 2", "",
               "<div id=b style='position:absolute;width:50px;top:500px;height:20px'><div id=a style='position:absolute;width:50px;top:300px;height:20px'></div></div><s id=t style='height:700px'></s>",
               3, "a 3:0,0+50x20 | b 2:0,100+50x20 | t 1:0,0+400x400 2:0,0+400x300"},
           {"all content absolute", "",
               "<div id=a style='position:absolute;width:50px;top:0;height:20px'></div><div id=b style='position:absolute;width:50px;top:500px;height:20px'></div>",
               2, "a 1:0,0+50x20 | b 2:0,100+50x20"},
           {"body relative 100 high, a at 600", "body{position:relative}",
               "<div id=a style='position:absolute;width:50px;top:600px;height:20px'></div><s id=t style='height:100px'></s>",
               2, "a 2:0,200+50x20 | t 1:0,0+400x100"},
           {"area 300x200, then 400x400: bottom 0, right 0", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<div id=a style='position:absolute;width:50px;bottom:0;right:0;height:20px'></div><s id=t style='height:500px'></s>",
               2, "a 1:250,180+50x20 | t 1:0,0+300x200 2:0,0+400x300"},
           {"top 250px, right 0", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<div id=a style='position:absolute;width:50px;top:250px;right:0;height:20px'></div><s id=t style='height:500px'></s>",
               2, "a 2:250,50+50x20 | t 1:0,0+300x200 2:0,0+400x300"},
           {"top 200px, 100% both", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<div id=a style='position:absolute;width:50px;top:200px;width:100%;height:100%'></div><s id=t style='height:500px'></s>",
               2, "a 2:0,0+300x200 | t 1:0,0+300x200 2:0,0+400x300"},
           {"right 0, static top on page 2", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<s id=t style='height:300px'></s><div id=a style='position:absolute;width:50px;right:0;height:20px'></div>",
               2, "a 2:250,100+50x20 | t 1:0,0+300x200 2:0,0+400x100"},
           {"left 0, right 0, over both", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<div id=a style='position:absolute;width:50px;top:100px;left:0;right:0;width:auto;height:300px'></div><s id=t style='height:500px'></s>",
               2, "a 1:0,100+300x100 2:0,0+300x200 | t 1:0,0+300x200 2:0,0+400x300"},
           {"page 1 at 40,20: top 0, left 0", "@page{size:400px 400px;margin:0}@page:first{margin:20px 0 0 40px}",
               "<div id=a style='position:absolute;width:50px;top:0;left:0;height:20px'></div><s id=t style='height:500px'></s>",
               2, "a 1:40,20+50x20 | t 1:40,20+360x380 2:0,0+400x120"},
           {"page 1 at 40,20: top 380px, left 0", "@page{size:400px 400px;margin:0}@page:first{margin:20px 0 0 40px}",
               "<div id=a style='position:absolute;width:50px;top:380px;left:0;height:20px'></div><s id=t style='height:500px'></s>",
               2, "a 2:0,0+50x20 | t 1:40,20+360x380 2:0,0+400x120"},
           {"vertical-rl root: right 0 on page 1, right 500px", "html{writing-mode:vertical-rl}",
               "<div id=a style='position:absolute;width:50px;right:500px;top:0;height:20px'></div><s id=t style='width:300px;height:20px'></s>",
               2, "a 2:250,0+50x20 | t 1:100,0+300x20"},
           {"rtl: static on page 2", "html{direction:rtl}",
               "<s id=t style='height:500px'></s><div id=a style='position:absolute;width:50px;height:20px'></div>",
               2, "a 2:350,100+50x20 | t 1:0,0+400x400 2:0,0+400x100"},
           {"absolute named b alone", "@page a{margin-left:10px}@page b{margin-left:20px}@page c{margin-left:30px}@page d{margin-left:40px}",
               "<s id=t style='height:100px'></s><div id=a style='position:absolute;width:50px;page:b;height:20px'></div>",
               1, "a 1:0,100+50x20 | t 1:0,0+400x100"},
           {"names in an absolute one, twice", "@page a{margin-left:10px}@page b{margin-left:20px}@page c{margin-left:30px}@page d{margin-left:40px}",
               "<div id=a style='position:absolute;width:50px;top:0'><s id=i style='page:a'></s><s id=j style='page:b'></s></div><s id=t style='page:c'></s><s id=u style='page:d'></s>",
               2, "a 1:30,0+50x400 2:40,0+50x20 | i 1:30,0+50x20 | j 2:40,0+50x20 | t 1:30,0+370x20 | u 2:40,0+360x20"},
           {"anchored to a box on page 3", "",
               "<div id=a style='position:absolute;width:50px;position-anchor:--x;top:anchor(bottom);height:20px'></div><s id=t style='height:1000px'></s><s id=u style='height:30px;anchor-name:--x'></s>",
               3, "a 3:0,230+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200 | u 3:0,200+400x30"},
           {"anchored, found on page 1, to a box on page 2, up 300px", "",
               "<s id=t style='height:500px'></s><s id=u style='height:30px;anchor-name:--x'></s><div id=a style='position:absolute;width:50px;position-anchor:--x;top:calc(anchor(top) - 300px);height:20px'></div><s id=j style='height:500px'></s>",
               3, "a 1:0,200+50x20 | j 2:0,130+400x270 3:0,0+400x230 | t 1:0,0+400x400 2:0,0+400x100 | u 2:0,100+400x30"},
           {"a transform over two pages holds one", "",
               "<s id=t style='height:600px;transform:translateX(0)'><div id=a style='position:absolute;width:50px;top:450px;height:20px'></div></s>",
               2, "a 2:0,50+50x20 | t 1:0,0+400x400 2:0,0+400x200"},
       }) {
    expect(k);
  }
}

// What is fixed is "with respect to the page area of each page", "replicated on every page", whole, and what extends outside the area "will
// not print" (CSS Positioned Layout 3, 2.1). Firefox does so. Chromium takes the size of page 1's area for every page and shows what is past
// its end on the next. No text says where a static position is on the pages after: where it is on its own (Chromium); and on
// those before, it is past the end of their areas (both).
TEST(Page, AFixedBoxIsOnEveryPage) {
  for (const PositionedCase & k : std::vector<PositionedCase>{
           {"fixed: top 0 of 3 pages", "",
               "<div id=a style='position:fixed;width:50px;top:0;height:20px'></div><s id=t style='height:1000px'></s>",
               3, "a 1:0,0+50x20 2:0,0+50x20 3:0,0+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"fixed: last of 3 pages, bottom 0", "",
               "<s id=t style='height:1000px'></s><div id=a style='position:fixed;width:50px;bottom:0;height:20px'></div>",
               3, "a 1:0,380+50x20 2:0,380+50x20 3:0,380+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"fixed: static place on page 3", "",
               "<s id=t style='height:1000px'></s><div id=a style='position:fixed;width:50px;height:20px'></div>",
               3, "a 3:0,200+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"fixed: static place on page 1, 100 down", "",
               "<s id=t style='height:100px'></s><div id=a style='position:fixed;width:50px;height:20px'></div><s id=j style='height:900px'></s>",
               3, "a 1:0,100+50x20 2:0,100+50x20 3:0,100+50x20 | j 1:0,100+400x300 2:0,0+400x400 3:0,0+400x200 | t 1:0,0+400x100"},
           {"fixed: 500 high", "",
               "<div id=a style='position:fixed;width:50px;top:0;height:500px'></div><s id=t style='height:700px'></s>",
               2, "a 1:0,0+50x400 2:0,0+50x400 | t 1:0,0+400x400 2:0,0+400x300"},
           {"fixed: top 450px", "",
               "<div id=a style='position:fixed;width:50px;top:450px;height:20px'></div><s id=t style='height:700px'></s>",
               2, "t 1:0,0+400x400 2:0,0+400x300"},
           {"fixed: holds an absolute one, 600 down", "",
               "<div id=a style='position:fixed;width:50px;top:0;height:20px'><div id=b style='position:absolute;width:50px;top:600px;height:20px'></div></div><s id=t style='height:700px'></s>",
               2, "a 1:0,0+50x20 2:0,0+50x20 | t 1:0,0+400x400 2:0,0+400x300"},
           {"fixed: pages an absolute one makes", "",
               "<div id=a style='position:fixed;width:50px;top:0;height:20px'></div><div id=b style='position:absolute;width:50px;top:1050px;height:20px'></div><s id=t style='height:100px'></s>",
               3, "a 1:0,0+50x20 2:0,0+50x20 3:0,0+50x20 | b 3:0,250+50x20 | t 1:0,0+400x100"},
           // Page 3 is left blank, which neither browser does (4.2).
           {"fixed: with a blank page", "",
               "<div id=a style='position:fixed;width:50px;top:0;height:20px'></div><s id=t style='height:20px'></s><s id=j style='break-before:left'></s><s id=k style='break-before:left'></s>",
               4, "a 1:0,0+50x20 2:0,0+50x20 3:0,0+50x20 4:0,0+50x20 | j 2:0,0+400x20 | k 4:0,0+400x20 | t 1:0,0+400x20"},
           {"fixed: break-before page in it", "",
               "<div id=a style='position:fixed;width:50px;top:0'><s id=i></s><s id=j style='break-before:page'></s></div><s id=t style='height:700px'></s>",
               2, "a 1:0,0+50x40 2:0,0+50x40 | i 1:0,0+50x20 2:0,0+50x20 | j 1:0,20+50x20 2:0,20+50x20 | t 1:0,0+400x400 2:0,0+400x300"},
           {"root fixed, 900 high", "html{margin:0;position:fixed;width:100px}body{margin:0}",
               "<s id=t style='height:900px'></s>",
               1, "t 1:0,0+100x400"},
           {"fixed: bottom and right 0", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<div id=a style='position:fixed;width:50px;bottom:0;right:0;height:20px'></div><s id=t style='height:500px'></s>",
               2, "a 1:250,180+50x20 2:350,380+50x20 | t 1:0,0+300x200 2:0,0+400x300"},
           {"fixed: 100% both", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<div id=a style='position:fixed;width:50px;top:0;width:100%;height:100%'></div><s id=t style='height:500px'></s>",
               2, "a 1:0,0+300x200 2:0,0+400x400 | t 1:0,0+300x200 2:0,0+400x300"},
           {"fixed: static, found on page 2", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<s id=t style='height:300px'></s><div id=a style='position:fixed;width:50px;height:20px'></div><s id=j style='height:500px'></s>",
               3, "a 2:0,100+50x20 3:0,100+50x20 | j 2:0,100+400x300 3:0,0+400x200 | t 1:0,0+300x200 2:0,0+400x100"},
           {"fixed: static, found on page 1", "@page{size:400px 400px;margin:0}@page:first{margin:0 100px 200px 0}",
               "<s id=t style='height:100px'></s><div id=a style='position:fixed;width:50px;height:20px'></div><s id=j style='height:500px'></s>",
               2, "a 1:0,100+50x20 2:0,100+50x20 | j 1:0,100+300x100 2:0,0+400x400 | t 1:0,0+300x100"},
           {"page 1 at 40,20: fixed, top 0, left 0", "@page{size:400px 400px;margin:0}@page:first{margin:20px 0 0 40px}",
               "<div id=a style='position:fixed;width:50px;top:0;left:0;height:20px'></div><s id=t style='height:500px'></s>",
               2, "a 1:40,20+50x20 2:0,0+50x20 | t 1:40,20+360x380 2:0,0+400x120"},
           {"fixed holds a 500 high one", "",
               "<div id=a style='position:fixed;width:50px;top:0;height:20px'><div id=b style='position:absolute;width:50px;height:500px'></div></div><s id=t style='height:700px'></s>",
               2, "a 1:0,0+50x20 2:0,0+50x20 | b 1:0,0+50x400 2:0,0+50x400 | t 1:0,0+400x400 2:0,0+400x300"},
           {"fixed: names in it", "@page a{margin-left:10px}@page b{margin-left:20px}@page c{margin-left:30px}@page d{margin-left:40px}",
               "<div id=a style='position:fixed;width:50px;top:0'><s id=i style='page:a'></s><s id=j style='page:b'></s></div><s id=t style='height:100px'></s>",
               1, "a 1:0,0+50x40 | i 1:0,0+50x20 | j 1:0,20+50x20 | t 1:0,0+400x100"},
           {"nested: b in a at the end, back to page 1", "",
               "<s id=t style='height:1000px'></s><div id=a style='position:absolute;width:50px;top:500px;height:20px'><div id=b style='position:absolute;width:50px;top:0;height:20px;position:fixed'></div></div>",
               3, "a 2:0,100+50x20 | b 1:0,0+50x20 2:0,0+50x20 3:0,0+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"in a containing block that is not the initial one, back to page 1", "",
               "<div style='position:relative'><s id=t style='height:1000px'></s><div id=a style='position:absolute;width:50px;top:10px;height:20px'></div></div>",
               3, "a 1:0,10+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
           {"the same, found in another there", "",
               "<div style='will-change:transform'><s id=t style='height:1000px'></s><div style='position:absolute;width:50px;top:500px;height:20px'><div id=b style='position:fixed;width:50px;top:10px;height:20px'></div></div></div>",
               3, "b 1:0,10+50x20 | t 1:0,0+400x400 2:0,0+400x400 3:0,0+400x200"},
       }) {
    expect(k);
  }
}

// What overflows a positioned box that is not divided goes on as in flow; a positioned box moves no break of what is in flow; and nothing of
// a fixed box is on another page, wherever a transform or an inset has it.
TEST(Page, APositionedBoxPastItsPage) {
  for (const PositionedCase & k : std::vector<PositionedCase>{
           {"overflows two pages", "", "<div id=a style='position:absolute;top:0;width:50px;height:700px;contain:size'><div id=i style='height:1500px'></div></div>",
               4, "a 1:0,0+50x400 2:0,0+50x300 | i 1:0,0+50x400 2:0,0+50x400 3:0,0+50x400 4:0,0+50x300"},
           {"overflows from page 2", "", "<div id=a style='position:absolute;top:500px;width:50px;height:20px;contain:size'><div id=i style='height:400px'></div></div>",
               3, "a 2:0,100+50x20 | i 2:0,100+50x300 3:0,0+50x100"},
           {"clips that", "", "<div id=a style='position:absolute;top:0;width:50px;height:700px;contain:size;overflow:hidden'><div id=i style='height:1500px'></div></div>",
               2, "a 1:0,0+50x400 2:0,0+50x300 | i 1:0,0+50x400 2:0,0+50x400"},
           {"beside lines that all fit", "body{font:20px/20px Ahem}",
               "<p id=t style='margin:0;width:100px'>XXX XXX</p><div id=a style='position:absolute;top:0;width:50px;height:900px;contain:size'></div>",
               3, "a 1:0,0+50x400 2:0,0+50x400 3:0,0+50x100 | t 1:0,0+100x40"},
           {"fixed, moved past the end", "", "<s id=t style='height:500px'></s><div id=a style='position:fixed;top:300px;width:50px;height:50px;transform:translateY(80px)'></div>",
               2, "a 1:0,300+50x50 2:0,300+50x50 | t 1:0,0+400x400 2:0,0+400x100"},
           {"the same, over what no break divides", "", "<s id=t style='height:500px;contain:size'></s><div id=a style='position:fixed;top:300px;width:50px;height:50px;transform:translateY(80px)'></div>",
               2, "a 1:0,300+50x50 2:0,300+50x50 | t 1:0,0+400x400 2:0,0+400x100"},
           // A blank page is not one of those the initial containing block's coordinates run over.
           {"past a blank page", "", "<s id=t></s><s id=j style='break-before:right'></s><div id=a style='position:absolute;top:500px;width:50px;height:400px'></div>",
               4, "a 3:0,100+50x300 4:0,0+50x100 | j 3:0,0+400x20 | t 1:0,0+400x20"},
       }) {
    expect(k);
  }
}

// What was found for an earlier page is for one laying of the pages after another, of the same document: a change drops it, and what was told
// of anything does not stand.
TEST(Page, WhatAPageLacksIsToldToTheNextLayout) {
  Page p(block("i", "", "850px") + "<div id=a style='position:absolute;top:10px;width:50px;height:20px'></div>", "html,body{margin:0}");
  Context cx(p);
  EXPECT_TRUE(glay_context_pages_settled(cx.c));
  Printed all = print(cx.c);
  EXPECT_TRUE(glay_context_pages_settled(cx.c));
  EXPECT_EQ(placed(p, all), "a 1:0,10+50x20 | i 1:0,0+400x400 2:0,0+400x400 3:0,0+400x50");
  Printed same = print(cx.c, 400, 400, 40, &all);
  EXPECT_FALSE(same.pages[0].stands);
  EXPECT_EQ(placed(p, same), placed(p, all));
  EXPECT_EQ(placed(p, print(cx.c, 300)), "a 1:0,10+50x20 | i 1:0,0+300x400 2:0,0+300x400 3:0,0+300x50");
  {
    // The pages of a layout that was told nothing yet do not stand in the one that is, nor does what it found once the document changed.
    Page q(block("i", "", "450px") + "<div id=a style='position:absolute;top:10px;width:50px;height:20px'></div>" + block("j", "", "900px"), "html,body{margin:0}");
    Context cq(q);
    Printed untold = print(cq.c, 400, 400, 2);
    EXPECT_EQ(placed(q, untold), "i 1:0,0+400x400 2:0,0+400x50 | j 2:0,50+400x350");
    Printed told = print(cq.c, 400, 400, 40, &untold);
    EXPECT_EQ(told.error, "");
    EXPECT_EQ(placed(q, told), "a 1:0,10+50x20 | i 1:0,0+400x400 2:0,0+400x50 | j 2:0,50+400x350 3:0,0+400x400 4:0,0+400x150");
    Context cr(q);
    Printed left = print(cr.c, 400, 400, 2);
    const std::string style = "position:absolute;top:410px;width:50px;height:20px";
    ASSERT_EQ(gmark_tree_element_set_attribute(q.el("#a"), nullptr, nullptr, "style", style.c_str(), style.size()), GMARK_TREE_OK);
    q.sync();
    const GLAY_Change change = {q.el("#a"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cr.c, &change, 1, nullptr), GLAY_OK);
    Printed now = print(cr.c, 400, 400, 1);
    EXPECT_EQ(placed(q, now), "i 1:0,0+400x400");
    // Not even where the box found is not what changed: page 1 cannot know of it until page 2 has found it again.
    Page s(block("i", "", "450px") + "<div id=a style='position:absolute;top:10px;width:50px;height:20px'></div>" + block("j", "", "900px"), "html,body{margin:0}");
    Context cs(s);
    Printed before = print(cs.c, 400, 400, 2);
    ASSERT_EQ(gmark_tree_element_set_attribute(s.el("#i"), nullptr, nullptr, "style", "height:460px", 12), GMARK_TREE_OK);
    s.sync();
    const GLAY_Change taller = {s.el("#i"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cs.c, &taller, 1, nullptr), GLAY_OK);
    EXPECT_EQ(placed(s, print(cs.c, 400, 400, 1)), "i 1:0,0+400x400");
  }
  for (const char * style : {"position:absolute;top:410px;width:50px;height:20px", "position:static;width:50px;height:20px", "display:none"}) {
    Printed was = print(cx.c);
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "style", style, std::string(style).size()), GMARK_TREE_OK);
    p.sync();
    const GLAY_Change change = {p.el("#a"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    Printed now = print(cx.c, 400, 400, 40, &was);
    Context fresh(p);
    EXPECT_EQ(now.error, "") << style;
    EXPECT_EQ(placed(p, now), placed(p, print(fresh.c))) << style;
  }
}

// What of a fixed box extends outside the page area "will not print" (CSS Positioned Layout 3, 2.1): it is drawn through the clip at the page
// area that what is in flow is drawn through.
TEST(Page, AFixedBoxIsClippedToThePageArea) {
  Page p("<div id=i style='height:100px'></div><div id=a style='position:fixed;top:0;width:50px;height:500px'></div>", "@page{margin:20px}html,body{margin:0}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.error, "");
  GLAY_PaintList * list = nullptr;
  ASSERT_EQ(glay_context_paint_list(cx.c, all.pages[0].result, &list, nullptr), GLAY_OK);
  size_t node[2] = {0, 0};
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    const void * n = it->box ? glay_box_node(it->box) : nullptr;
    if (it->kind == GLAY_PAINT_DECORATIONS && n && (n == p.el("#i") || n == p.el("#a"))) {
      node[n == p.el("#a")] = it->node;
    }
  }
  EXPECT_NE(node[0], 0u);
  EXPECT_EQ(node[1], node[0]);
  glay_paint_list_destroy(list);
}

// Their sizes and places (CSS Paged Media 3, "Computing Page-margin Box Dimensions").
TEST(Page, MarginBoxesAreSizedByTheirSide) {
  struct Case {
    const char * page, * at;
  };
  for (const Case & k : std::vector<Case>{
           {"@top-left-corner{content:'XX XX';}@top-left{content:'XX XX';}@top-center{content:'XX XX';}@top-right{content:'XX XX';}@top-right-corner{content:'XX XX';}@right-top{content:'XX XX';}@right-middle{content:'XX XX';}@right-bottom{content:'XX XX';}@bottom-right-corner{content:'XX XX';}@bottom-right{content:'XX XX';}@bottom-center{content:'XX XX';}@bottom-left{content:'XX XX';}@bottom-left-corner{content:'XX XX';}@left-bottom{content:'XX XX';}@left-middle{content:'XX XX';}@left-top{content:'XX XX';}",
               "tlc 0,0+50x50 | tl 50,0+100x50 | tc 150,0+100x50 | tr 250,0+100x50 | trc 350,0+50x50 | rt 350,50+50x100 | rm 350,150+50x100 | rb 350,250+50x100 | brc 350,350+50x50 | br 250,350+100x50 | bc 150,350+100x50 | bl 50,350+100x50 | blc 0,350+50x50 | lb 0,250+50x100 | lm 0,150+50x100 | lt 0,50+50x100"},
           {"@top-left{content:'XX XX';}", "tl 50,0+300x50"},
           {"@top-left{content:'XX XX';}@top-right{content:'XXXX'}", "tl 50,0+166.6562x50 | tr 216.6562,0+133.3281x50"},
           {"@top-left{content:'XXXXXXXXXX XXXXXXXXXX XX'}@top-right{content:'XXXXXXXXXX XXXXX XXXX'}", "tl 50,0+156x50 | tr 206,0+144x50"},
           {"@top-left{content:'XXXXXXXXXXXXXXXXXXXX'}@top-right{content:'XXXXXXXXXXXXXXXXXXXXXXXXXX'}",
               "tl 50,0+130.4219x50 | tr 180.4219,0+169.5625x50"},
           {"@top-center{content:'XX XX';}", "tc 50,0+300x50"},
           {"@top-left{content:'XXXXXXXX'}@top-center{content:'XX XX';}", "tl 50,0+114.2812x50 | tc 164.2812,0+71.42188x50"},
           {"@top-left{content:'XXXXXXXX'}@top-center{content:'XX XX';}@top-right{content:'XX XX';}",
               "tl 50,0+114.2812x50 | tc 164.2812,0+71.42188x50 | tr 235.7031,0+114.2812x50"},
           {"@top-left{content:'XX XX';}@top-center{content:'XX XX';width:100px}@top-right{content:'XX XX';}",
               "tl 50,0+100x50 | tc 150,0+100x50 | tr 250,0+100x50"},
           {"@top-left{content:'XX XX';width:100px}@top-center{content:'XX XX';}@top-right{content:'XX XX';width:20px}",
               "tl 50,0+100x50 | tc 150,0+100x50 | tr 330,0+20x50"},
           // (Chromium gives each a third.)
           {"@top-left{content:''}@top-center{content:''}@top-right{content:''}", "tl 50,0+75x50 | tc 125,0+150x50 | tr 275,0+75x50"},
           {"@top-left{content:''}@top-right{content:''}", "tl 50,0+150x50 | tr 200,0+150x50"},
           {"@top-left{content:''}@top-center{content:'XX XX';}@top-right{content:''}", "tl 50,0+0x50 | tc 50,0+300x50 | tr 350,0+0x50"},
           {"@top-left{content:'XX XX';margin:5px;border:3px solid;padding:7px}@top-right{content:'XX XX';margin:0 10px;padding:0 5px}",
               "tl 55,5+140x40 | tr 210,0+130x50"},
           {"@top-left{content:'XX XX';width:20%;height:20%;margin:10%;padding:10%}@right-middle{content:'XX XX';width:20%;height:20%;margin:10%;padding:10%}",
               "tl 80,25+120x20 | rm 355,140+20x120"},
           {"@top-left{content:'XX XX';box-sizing:border-box;width:100px;height:30px;padding:10px;margin:0}", "tl 50,20+100x30"},
           // The maximum is "the computed value for 'width'" of a second turn: Chromium leaves most of them out.
           {"@top-left{content:'XX XX';max-width:50px}@top-right{content:'XX XX';}", "tl 50,0+50x50 | tr 100,0+250x50"},
           {"@top-left{content:'XXXXXXXXXX'}@top-right{content:'XX XX';min-width:200px}", "tl 50,0+100x50 | tr 150,0+200x50"},
           {"@top-left{content:'XX XX';}@top-center{content:'XX XX';max-width:40px}@top-right{content:'XX XX';}",
               "tl 50,0+130x50 | tc 180,0+40x50 | tr 220,0+130x50"},
           {"@top-left{content:'XX XX';}@top-center{content:'XX XX';min-width:200px}@top-right{content:'XX XX';}",
               "tl 50,0+50x50 | tc 100,0+200x50 | tr 300,0+50x50"},
           {"@top-left{content:'XX XX';max-width:60px}@top-right{content:'XX XX';min-width:270px}", "tl 50,0+30x50 | tr 80,0+270x50"},
           {"@top-left{content:'XX XX';margin:auto}", "tl 50,0+300x50"},
           {"@top-left{content:'XX XX';height:20px;margin:auto}", "tl 50,15+300x20"},
           {"@top-left{content:'XX XX';height:20px;margin:5px 0 7px}@bottom-left{content:'XX XX';height:20px;margin:5px 0 7px}",
               "tl 50,23+300x20 | bl 50,355+300x20"},
           {"@top-left{content:'XX XX';height:80px;margin:auto}@bottom-left{content:'XX XX';height:80px;margin:auto}",
               "tl 50,-30+300x80 | bl 50,350+300x80"},
           {"@top-left{content:'XX XX';height:80px}@bottom-left{content:'XX XX';height:80px}@left-middle{content:'XX XX';width:80px}@right-middle{content:'XX XX';width:80px}",
               "tl 50,-30+300x80 | rm 350,50+80x300 | bl 50,350+300x80 | lm -30,50+80x300"},
           {"@top-left-corner{content:'XX XX';width:20px;height:20px;margin:3px}@bottom-right-corner{content:'XX XX';width:20px;height:20px;margin:3px}",
               "tlc 27,27+20x20 | brc 353,353+20x20"},
           {"@top-left{content:'XX XX';min-height:70px}@bottom-left{content:'XX XX';height:10px;min-height:30px}",
               "tl 50,-20+300x70 | bl 50,350+300x30"},
           {"@top-left{content:'XX XX';max-height:20px}@bottom-left{content:'XX XX';max-height:20px}", "tl 50,30+300x20 | bl 50,350+300x20"},
           {"@top-left{content:'XX XX';max-height:20px;margin:auto}", "tl 50,15+300x20"},
           {"@left-top{content:'XX XX XX'}@left-bottom{content:'XX'}", "lb 0,250+50x100 | lt 0,50+50x200"},
           {"@left-top{content:'XX XX XX'}@left-middle{content:'XX XX';}@left-bottom{content:'XX'}",
               "lb 0,230+50x120 | lm 0,170+50x60 | lt 0,50+50x120"},
           {"@left-top{content:'XXX XXX XXX XXX'}@left-bottom{content:'X X X X X X'}", "lb 0,250+50x100 | lt 0,50+50x200"},
           {"border:10px solid;padding:20px;@top-left{content:'XX XX';}@top-right{content:'XX XX';}@left-middle{content:'XX XX';}@top-left-corner{content:'XX XX';}",
               "tlc 0,0+50x50 | tl 50,0+150x50 | tr 200,0+150x50 | lm 0,50+50x300"},
           {"margin:0;@top-left{content:'XX XX';}@left-middle{content:'XX XX';}@top-left-corner{content:'XX XX';}",
               "tlc 0,0+0x0 | tl 0,0+400x0 | lm 0,0+0x400"},
           {"margin:-10px;@top-left{content:'XX XX';}@left-middle{content:'XX XX';}", "tl -10,0+420x0 | lm 0,-10+0x420"},
           {"@top-left{content:'XX XX';width:min-content}@top-right{content:'XX XX';width:max-content}", "tl 50,0+20x50 | tr 300,0+50x50"},
           {"@top-left{content:'XX XX';width:fit-content}@top-right{content:'XX XX';width:stretch}", "tl 50,0+50x50 | tr 50,0+300x50"},
           {"@top-left{writing-mode:vertical-rl;content:'XX XX XX XX'}@top-right{writing-mode:vertical-rl;content:'XX'}",
               "tl 50,0+200x50 | tr 250,0+100x50"},
           {"@left-top{writing-mode:vertical-rl;content:'XX XX'}@left-bottom{writing-mode:vertical-rl;content:'XXXX'}",
               "lb 0,216.6562+50x133.3281 | lt 0,50+50x166.6562"},
           {"@top-left{content:'XX XX';margin:0 -20px}@top-right{content:'XX XX';margin-left:-30px}", "tl 30,0+140x50 | tr 120,0+230x50"},
           {"@top-left{content:'XX XX';width:50px;margin:0 auto}@top-right{content:'XX XX';width:50px;margin-left:auto}",
               "tl 50,0+50x50 | tr 300,0+50x50"},
           {"@top-left{content:'XX XX';width:10vw;height:5vh}", "tl 50,35.60938+48x14.39062"},
           {"@top-left{content:'XX XX';aspect-ratio:1;height:20px}", "tl 50,30+300x20"},
           // (`none` is no counter's name: the declaration is invalid. Chromium makes an empty box.)
           {"@top-left{content:counter(page)}@top-right{content:counter(none)}", "tl 50,0+300x50"},
           {"@top-left{content:none}@top-right{content:normal}@bottom-left{content:''}", "bl 50,350+300x50"},
           {"@top-left{content:'XX XX';}@top-right{content:'XX XX';width:200px}", "tl 50,0+100x50 | tr 150,0+200x50"},
           {"@top-left{content:'XX XX';width:100px}@top-right{content:'XX XX';width:100px}", "tl 50,0+100x50 | tr 250,0+100x50"},
           {"@top-left{content:'XX XX';width:250px}@top-right{content:'XX XX';width:250px}", "tl 50,0+250x50 | tr 100,0+250x50"},
           {"@top-left{content:'XX XX';width:100px}", "tl 50,0+100x50"},
           {"@top-left{content:'XX XX';float:right;position:absolute;display:inline;width:50px}", "tl 50,0+50x50"},
           {"@top-left{content:'XX XX';width:100px}@top-center{content:'XX XX';}@top-right{content:'XX XX';}",
               "tl 50,0+100x50 | tc 150,0+100x50 | tr 250,0+100x50"},
           {"@top-left{content:'XX XX';width:10px}@top-center{content:'XX XX';}@top-right{content:'XXXXXXXX'}",
               "tl 50,0+10x50 | tc 164.2812,0+71.42188x50 | tr 235.7031,0+114.2812x50"},
           {"@top-left{content:'XX XX';width:100px}@top-center{content:'XX XX';}", "tl 50,0+100x50 | tc 150,0+100x50"},
           {"@top-left{content:'XXXXXXXXXX XXXXX'}@top-center{content:'XXXXXXXXXX XXXXX'}@top-right{content:'XX XX';}",
               "tl 50,0+100x50 | tc 150,0+100x50 | tr 250,0+100x50"},
           {"@top-left{content:'XXXXXXXXXXXXXXXXXXXX'}@top-center{content:'XXXXXXXXXXXXXXXXXXXX'}@top-right{content:'XX XX';}",
               "tl 50,0+100x50 | tc 150,0+100x50 | tr 250,0+100x50"},
           {"@top-left{content:'XX XX';max-width:100px}", "tl 50,0+100x50"},
           {"@top-left{content:'XXXXXXXXXX';max-width:50px}@top-right{content:'XX XX';}", "tl 50,0+50x50 | tr 100,0+250x50"},
           {"@top-left{content:'XX XX';max-width:0}@top-right{content:'XX XX';}", "tl 50,0+0x50 | tr 50,0+300x50"},
           // One box's maximum gives the other what takes it over its own.
           {"@top-left{content:'XXXX';max-width:50px}@top-right{content:'XX';max-width:120px}", "tl 50,0+50x50 | tr 230,0+120x50"},
           {"@left-top{content:'XX XX';max-height:40px}@left-bottom{content:'XX XX';}", "lb 0,90+50x260 | lt 0,50+50x40"},
           {"@top-center{content:'XX XX';max-width:80px}", "tc 160,0+80x50"},
           // (Chromium shares out what the minimum leaves.)
           {"@top-left{content:'XX XX';min-width:120px;max-width:60px}@top-right{content:'XX XX';}", "tl 50,0+120x50 | tr 170,0+180x50"},
           {"@top-left{content:'XX XX';}@top-center{content:''}@top-right{content:'XX XX';}", "tl 50,0+150x50 | tc 200,0+0x50 | tr 200,0+150x50"},
           {"@top-left{content:''}@top-center{content:'';padding:0 10px}@top-right{content:''}", "tl 50,0+0x50 | tc 50,0+300x50 | tr 350,0+0x50"},
           {"@top-left{content:'XX XX';width:fit-content}@top-right{content:'XX XX';}", "tl 50,0+50x50 | tr 100,0+250x50"},
           {"@top-left{content:'XX XX';height:min-content}@bottom-left{content:'XX XX';height:max-content}", "tl 50,40+300x10 | bl 50,350+300x10"},
           {"@top-left{content:'XX XX';height:stretch;margin:5px}", "tl 55,5+290x40"},
           {"@top-left{content:'XX XX';width:calc(50% - 10px)}@top-right{content:'XX XX';}", "tl 50,0+140x50 | tr 190,0+160x50"},
       }) {
    Page p(block("i"), std::string("@page{size:400px;margin:50px;font:10px/10px Ahem;") + k.page + "}html,body{margin:0}");
    Context cx(p);
    Printed all = print(cx.c, 480, 288);
    EXPECT_EQ(all.error, "") << k.page;
    EXPECT_EQ(all.pages.empty() ? "" : margins(all.pages[0]), k.at) << k.page;
  }
}

// "Page-Margin Box Definitions" (CSS Paged Media 3): the default alignment of each, always in the vertical axis.
TEST(Page, MarginBoxesAlignTheirContent) {
  struct Case {
    const char * page, * at;
  };
  for (const Case & k : std::vector<Case>{
           {"@top-left-corner{}@left-top{}@left-middle{}@left-bottom{}@bottom-center{}",
               "tlc 0,0+50x50 at 0,20+50x10 | bc 50,350+300x50 at 0,20+300x10 | lb 0,250+50x100 at 0,90+50x10 | lm 0,150+50x100 at 0,45+50x10 | "
               "lt 0,50+50x100 at 0,0+50x10"},
           {"vertical-align:bottom;@top-left{vertical-align:top}@top-right{vertical-align:bottom;padding:5px;border:1px solid}@bottom-left{vertical-align:inherit}",
               "tl 50,0+115.375x50 at 0,0+115.375x10 | tr 165.375,0+184.6094x50 at 6,34+172.6094x10 | bl 50,350+300x50 at 0,40+300x10"},
           {"@top-left{vertical-align:baseline}@top-right{vertical-align:5px}", "tl 50,0+150x50 at 0,0+150x10 | tr 200,0+150x50 at 0,0+150x10"},
           // What does not fit hangs over at the end alone, as in a table cell.
           {"@top-left{height:4px}@bottom-left{height:4px;vertical-align:bottom}", "tl 50,46+300x4 at 0,0+300x10 | bl 50,350+300x4 at 0,0+300x10"},
           // "It always performs alignment in the vertical dimension, regardless of writing mode": Chromium moves the lines across instead.
           {"@top-left{writing-mode:vertical-rl}@bottom-left{writing-mode:vertical-rl;vertical-align:bottom}",
               "tl 50,0+300x50 at 290,15+10x20 | bl 50,350+300x50 at 290,30+10x20"},
       }) {
    std::string css = k.page;
    for (size_t i = 0; (i = css.find('{', i)) != std::string::npos;) {
      css.insert(++i, "content:'XX';");
    }
    Page p(block("i"), "@page{size:400px;margin:50px;font:10px/10px Ahem;" + css + "}html,body{margin:0}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.error, "") << css;
    EXPECT_EQ(margins(all.pages[0], true), k.at) << css;
  }
}

// "Page Backgrounds and Painting Order": the document is "a single element with a z-index value of '0'" among them, and a blank page has them.
TEST(Page, MarginBoxesArePaintedAroundTheDocument) {
  Page p(block("i", "position:relative;z-index:9") + block("j", "break-before:right"),
      "@page{margin:50px;background:red;@bottom-left{content:'1';z-index:-1;color:red}@top-left{content:'2'}@top-right{content:'3';z-index:3}"
      "@left-top{content:'4';z-index:-1}@top-center{content:'5';position:fixed;opacity:0;z-index:0}@right-top{content:'6';z-index:2;visibility:hidden}}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 3u) << all.error;
  for (size_t k = 0; k < 3; k++) {
    GLAY_PaintList * list = nullptr;
    ASSERT_EQ(glay_context_paint_list(cx.c, all.pages[k].result, &list, nullptr), GLAY_OK);
    std::string order, last;
    std::set<const GLAY_Box *> texts;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      EXPECT_TRUE(it->kind != GLAY_PAINT_TEXT || texts.insert(it->box).second) << "text painted twice, page " << k << " item " << i;
      const GLAY_Box * top = it->box;
      while (glay_box_parent(top)) {
        top = glay_box_parent(top);
      }
      const int area = glay_box_pseudo(top) - GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER;
      const std::string now = it->kind == GLAY_PAINT_PAGE_BACKGROUND ? "page"
          : it->kind == GLAY_PAINT_CANVAS ? "canvas"
          : glay_box_pseudo(top) != GLAY_PSEUDO_NONE && area >= 0 ? std::to_string(area)
          : glay_box_node(it->box) == p.el("#i") ? "i"
          : glay_box_node(it->box) == p.el("#j") ? "j" : last;
      order += now == last ? "" : (order.empty() ? "" : " ") + now;
      last = now;
      for (size_t n = it->node; area >= 0 && now == std::to_string(area) && n; n = glay_paint_list_node(list, n)->parent) {
        EXPECT_NE(glay_paint_list_node(list, n)->kind, GLAY_PAINT_NODE_CLIP) << now;
      }
    }
    glay_paint_list_destroy(list);
    EXPECT_EQ(order, k == 0 ? "page 11 15 canvas i 1 2 5 3" : k == 1 ? "page 11 15 canvas 1 2 5 3" : "page 11 15 canvas j 1 2 5 3") << k;
  }
}

// `page-margin-safety` (CSS Paged Media 3): the printer leaves 30px blank at the top, 29px at the right, 28px at the bottom and 27px at the left.
TEST(Page, MarginsKeepOffWhatThePrinterLeavesBlank) {
  struct Case {
    const char * page, * at, * boxes;
  };
  for (const Case & k : std::vector<Case>{
           {"margin:10px 40px", "400x400 | 40,10+320x20", ""},
           {"margin:10px 40px;page-margin-safety:none", "400x400 | 40,10+320x20", ""},
           {"margin:10px 40px;page-margin-safety:clamp", "400x400 | 40,30+320x20", ""},
           {"margin:10px 40px;page-margin-safety:add", "400x400 | 67,40+264x20", ""},
           {"margin:auto;page-margin-safety:clamp", "400x400 | 27,30+344x20", ""},
           {"margin:auto;width:300px;page-margin-safety:clamp", "400x400 | 50,30+300x20", ""},
           {"margin:auto;width:360px;page-margin-safety:clamp", "416x400 | 27,30+360x20", ""},
           {"margin:auto;width:300px;page-margin-safety:add", "456x400 | 77,30+300x20", ""},
           {"margin:50px;@top-left{content:'X';page-margin-safety:clamp}@top-center{content:'X';margin-top:5px;page-margin-safety:add}@top-right{content:'X';margin:5px}",
               "400x400 | 50,50+300x20", "tl 50,30+120x20 | tc 170,35+60x15 | tr 235,5+110x40"},
           // Both margins `auto`: they are equal, and what the outer one lacks is taken from the inner one as far as that has it.
           {"margin:50px;@left-top{content:'X';width:10px;margin:auto;page-margin-safety:add}@left-middle{content:'X';width:40px;margin:auto;page-margin-safety:clamp}"
            "@left-bottom{content:'X';width:4px;margin:auto;page-margin-safety:clamp}@right-middle{content:'X';width:30px;margin:auto;page-margin-safety:clamp}",
               "400x400 | 50,50+300x20", "rm 350,50+30x300 | lb 27,250+4x100 | lm 10,150+40x100 | lt 27,50+10x100"},
           {"margin:50px;@top-left-corner{content:'X';page-margin-safety:clamp}@bottom-right-corner{content:'X';margin:5px;page-margin-safety:add}", "400x400 | 50,50+300x20",
               "tlc 27,30+23x20 | brc 355,355+11x12"},
       }) {
    Page p(block("i"), std::string("@page{size:400px;font:10px/10px Ahem;") + k.page + "}html,body{margin:0}");
    Context cx(p);
    Printed all = print(cx.c, 480, 288, 40, nullptr, 0, 30);
    ASSERT_EQ(all.error, "") << k.page;
    EXPECT_EQ(sizes(all).substr(5) + " | " + placed(p, all).substr(4), k.at) << k.page;
    EXPECT_EQ(margins(all.pages[0]), k.boxes) << k.page;
    Printed same = print(cx.c, 480, 288, 40, &all, 0, 30), other = print(cx.c, 480, 288, 40, &all, 0, 31);
    EXPECT_TRUE(same.pages[0].stands) << k.page;
    EXPECT_FALSE(other.pages[0].stands) << k.page;
  }
}

// "Page-based counters" (CSS Paged Media 3).
TEST(Page, MarginBoxesCount) {
  struct Case {
    const char * sheet, * body, * want;
  };
  const char * const three = "<p id=a></p><p id=b style='break-before:page'></p><p id=c style='break-before:page'></p>";
  for (const Case & k : std::vector<Case>{
           {"@page{@top-left{content:counter(page)' of 'counter(pages)}}", three, "[1 of 3] [2 of 3] [3 of 3]"},
           {"@page{counter-increment:page 2;@top-left{content:counter(page)}}", three, "[2] [4] [6]"},
           // A reset makes a counter for that page; the one that goes on is "incremented by 1 on every page of the document".
           {"@page{@top-left{content:counter(page)}}@page :first{counter-reset:page 40}", three, "[41] [1] [2]"},
           {"@page{counter-increment:pages 5;counter-reset:pages 9;@top-left{counter-increment:pages 3;content:counter(pages)}}", three, "[3] [3] [3]"},
           {"@page{@top-left{content:counter(foo)}}@page :first{counter-increment:foo 2}@page :right{counter-increment:foo 2}", three, "[2] [2] [4]"},
           {"@page{@top-left{counter-increment:page 10;content:counter(page)}@top-right{content:counter(page)}}", three, "[11][1] [12][2] [13][3]"},
           {"@page{@top-left{content:counters(page,'.')}}", "<p style='counter-reset:page 7'></p>", "[1]"},
           // What a margin box resets "obscures any counters of the same name in both the page context and the document".
           {"html{counter-reset:n 10}@page{counter-increment:n;@top-left{counter-reset:n 2;counter-increment:n;content:counters(n,'.')}}", three, "[3] [3] [3]"},
           {"html{counter-reset:n 10}@page{counter-increment:n;@top-left{counter-increment:n;content:counters(n,'.')}}", three, "[12] [13] [14]"},
           // A counter of the document is as it is at the start of the page, inside what goes on over the break.
           {"p{counter-increment:n}@page{@top-left{content:counter(n)}}", three, "[0] [1] [2]"},
           {"div{counter-reset:n 5}p{counter-increment:n}@page{@top-left{content:counters(n,'.')}}",
               "<div><p></p><p style='break-before:page'></p></div><p style='break-before:page'></p>", "[0] [6] [7]"},
           {"p{counter-reset:n 7}@page{@top-left{content:counters(n,'.')}}", "<p style='height:500px'></p>", "[0] [7]"},
           {"span{counter-increment:n}body{font:100px/200px Ahem;counter-reset:n;orphans:1;widows:1}@page{@top-left{content:counter(n)}}",
               "<span>X</span><br><span>X</span><br><span>X</span><br><span>X</span>", "[0] [2]"},
           // One that the page touches begins with the document's value, and is the page's from there.
           {"p{counter-increment:n}@page{counter-increment:n 10;@top-left{content:counter(n)}}", three, "[10] [20] [30]"},
           {"div::before{content:counter(page)}@page{@top-left{content:counter(page)}}", "<div></div>", "[1]"},
           {"@page{quotes:'<' '>';@top-left{content:open-quote}@top-right{content:open-quote 'x'}}", "", "[<][<x]"},
           {"@page{@top-left{content:counter(page,upper-roman)}@top-right{content:none}@bottom-left{content:normal}}", three, "[I] [II] [III]"},
           {"@page{@top-left{content:'x'}}@page :blank{@top-left{content:'blank ' counter(page)}}", "<p></p><p style='break-before:right'></p>", "[x] [blank 2] [x]"},
       }) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(words(all), k.want) << k.sheet << k.body;
    EXPECT_TRUE(glay_context_pages_settled(cx.c));
    // Laid out again, each page stands.
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(words(again), k.want) << k.sheet << k.body;
    for (const GLAY_Page & page : again.pages) {
      EXPECT_TRUE(page.stands || strstr(k.sheet, "footnote")) << k.sheet << k.body; // (one with footnotes is laid out again)
    }
  }
}

// A container answers from the first page it is on (Chromium; no text says which of them), wherever that is.
TEST(Page, ContainersAnswerFromTheirFirstPage) {
  const std::string first = "@page{size:400px;margin:0}@page :first{margin-right:100px}", then = "@page{size:400px;margin:0 100px 0 0}@page :first{margin-right:0}",
                    even = "@page{size:400px;margin:0}", wide = "@container c (width>350px){.q{height:50px}}";
  const std::string a = "<div class=q id=a></div>", b = "<div class=q id=b></div>", tall = "<div style='height:450px'></div>";
  struct Case {
    std::string sheet, body;
    const char * want;
    int passes;
  };
  for (const Case & k : std::vector<Case>{
           {even + wide, "<div class=c>" + a + "</div>", "a 1:0,0+30x50", 1},
           {even + wide, tall + "<div class=c>" + a + "</div>", "a 2:0,50+30x50", 2},
           {first + wide, "<div class=c>" + a + tall + b + "</div>", "a 1:0,0+30x20 | b 2:0,70+30x20", 1},
           {then + wide, "<div class=c>" + a + tall + b + "</div>", "a 1:0,0+30x50 | b 2:0,100+30x50", 1},
           {first + ".q{width:50cqw}", "<div class=c>" + a + tall + b + "</div>", "a 1:0,0+150x20 | b 2:0,70+150x20", 1},
           {then + ".q{width:50cqw}", "<div class=c>" + a + tall + b + "</div>", "a 1:0,0+200x20 | b 2:0,70+200x20", 1},
           {first + wide, tall + "<div class=c>" + a + "</div>", "a 2:0,50+30x50", 2},
           {then + wide, tall + "<div class=c>" + a + "</div>", "a 2:0,50+30x20", 2},
           {even + ".i{container:i/inline-size;width:100px}@container c (width>350px){.i{width:200px}}@container i (width>150px){.q{height:50px}}",
               tall + "<div class=c><div class=i id=b>" + a + "</div></div>", "a 2:0,50+30x50 | b 2:0,50+200x50", 3},
           // The height of a size container is all of it.
           {even + ".z{container:c/size;height:600px}@container c (height>500px){.q{width:200px}}", "<div class=z>" + a + tall + b + "</div>", "a 1:0,0+200x20 | b 2:0,70+200x20", 1},
           {even + ".z{container:c/size;height:600px}.q{height:10cqh}", "<div class=z>" + a + tall + b + "</div>", "a 1:0,0+30x60 | b 2:0,110+30x60", 1},
           // An answer moves what is asked about.
           {even + wide + ".q{break-inside:avoid;contain:size}", "<div style='height:360px'></div><div class=c>" + a + "</div>" + b, "a 2:0,0+30x50 | b 2:0,50+30x20", 1},
           {even + wide + "@container c (width>350px){.p{height:500px}}", "<div class=c><div class=p></div></div><div class=c>" + a + "</div>", "a 2:0,100+30x50", 1},
           {even + "@container c (width>350px){.q{break-before:page}}", "<div class=c><div style='height:30px'></div>" + a + "</div>", "a 2:0,0+30x20", 1},
           {first + wide, "<div class=c style='position:fixed;left:0;right:0;top:0'>" + a + "</div>" + tall + tall, "a 1:0,0+30x20 2:0,0+30x20 3:0,0+30x20", 1},
       }) {
    Page p(k.body, "html,body{margin:0}.c{container:c/inline-size}.q{height:20px;width:30px}" + k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all, true), k.want) << k.sheet << k.body;
    EXPECT_EQ(all.passes, k.passes) << k.sheet << k.body;
    // The answers are kept: laid out again, nothing has changed. (Pages with a positioned box are always laid out again.)
    Printed same = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(same.passes, 1) << k.sheet << k.body;
    EXPECT_EQ(placed(p, same, true), k.want) << k.sheet << k.body;
    for (const GLAY_Page & page : same.pages) {
      EXPECT_EQ(page.stands, k.body.find("fixed") == std::string::npos) << k.sheet << k.body;
    }
  }
}

// A container that the answers take away answers no more, and what is refused only of styles that do not stand is not refused.
TEST(Page, ContainersThatGoAndWhatGoesWithThem) {
  const std::string far = "<div style='height:450px'></div><div class=c><div class=i>", q = "<div class=q id=a></div></div></div>",
                    sheet = "@page{margin:0}html,body{margin:0}.c{container:c/inline-size}.i{container:i/inline-size}.q{height:20px;width:30px}";
  struct Case {
    const char * sheet, * want, * error;
    int passes;
  };
  for (const Case & k : {
           Case{"@container c (width>1px){.i{display:contents}}@container i (width>1px){.q{height:50px}}", "a 2:0,50+30x20", "", 3},
           Case{".q{float:footnote}@container c (width>1px){.q{float:none}}", "a 2:0,50+30x20", "", 2},
           Case{".q{float:footnote}@container c (width>1px){.q{height:30px}}", "a 2:0,370+30x30", "", 2},
           Case{"@container c (width>1px){.q{float:footnote}}", "a 2:0,380+30x20", "", 2},
       }) {
    Page p(far + q + "<div style='height:450px'></div>", sheet + k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error.substr(0, all.error.find(':', 10)), k.error) << k.sheet;
    if (!*k.error) {
      EXPECT_EQ(placed(p, all), k.want) << k.sheet;
      EXPECT_EQ(all.passes, k.passes) << k.sheet;
    }
  }
}

// What is known of a container is kept while others change, and while nothing asks for it.
TEST(Page, ContainersAreKeptUntilTheyAnswerOtherwise) {
  const std::string sheet = "@page{margin:0}html,body{margin:0}.c{container-type:inline-size}.q,.r{height:20px;width:50cqw}", tall = "<div style='height:450px'></div>";
  {
    Page p("<div class=c><div class=q id=a></div></div>" + tall + "<div class=c style='width:200px'><div class=q id=b></div></div>", sheet);
    Context cx(p);
    EXPECT_EQ(print(cx.c, 400).passes, 2);
    Printed narrower = print(cx.c, 300);
    EXPECT_EQ(narrower.passes, 1); // page 1 finds its own, and the one on page 2 is as it was
    EXPECT_EQ(placed(p, narrower), "a 1:0,0+150x20 | b 2:0,70+100x20");
  }
  Page p(tall + "<div class=c><div id=a style='height:20px'></div></div>", sheet);
  Context cx(p);
  EXPECT_EQ(print(cx.c).passes, 1);
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "class", "r", 1), GMARK_TREE_OK);
  p.sync();
  const GLAY_Change change = {p.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  Printed asked = print(cx.c);
  EXPECT_EQ(asked.passes, 1);
  EXPECT_EQ(placed(p, asked), "a 2:0,50+200x20");
}

// Answers that come back because the pages or the document did are no cycle.
TEST(Page, ContainersOfPagesThatAreChangedBeforeTheySettle) {
  for (bool sized : {true, false}) {
    Page p("<div style='height:450px'></div><div class=c id=c><div class=q id=a></div></div>",
        "@page{margin:0}html,body{margin:0}.c{container-type:inline-size}.q{height:20px;width:50cqw}");
    Context cx(p);
    for (double width : {400., 300., 400., 300.}) {
      if (!sized) {
        const std::string style = "width:" + num(width) + "px";
        ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#c"), nullptr, nullptr, "style", style.c_str(), style.size()), GMARK_TREE_OK);
        p.sync();
        const GLAY_Change change = {p.el("#c"), GLAY_CHANGE_STYLE};
        ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      }
      Printed once = print(cx.c, sized ? width : 400, 400, 40, nullptr, 0, 0, 1);
      EXPECT_EQ(once.error, "") << sized << " " << width;
    }
    Printed all = print(cx.c, sized ? 300 : 400);
    EXPECT_EQ(all.error, "") << sized;
    EXPECT_EQ(placed(p, all), "a 2:0,50+150x20 | c 2:0,50+300x20") << sized;
  }
}

// The pages are one picture that is cut last: where each box with an id of one letter is painted, as placed() says it, by the paint lists of all pages.
std::string painted(const Page & p, const Context & cx, const Printed & all) {
  std::map<const void *, std::string> ids;
  std::map<std::string, std::string> at;
  std::vector<const GLAY_LayoutResult *> pages;
  std::string out;
  const void * faint = p.el("[style*=opacity]");
  for (char k = 'a'; k <= 'z'; k++) {
    if (const void * el = p.el((std::string("#") + k).c_str())) {
      ids[el] = std::string(1, k);
    }
  }
  for (const GLAY_Page & page : all.pages) {
    pages.push_back(page.result);
  }
  for (size_t i = 0; i < pages.size(); i++) {
    GLAY_PaintList * list = nullptr;
    size_t canvases = 0;
    std::vector<const GLAY_PaintItem *> in; // the groups round an item
    EXPECT_EQ(glay_context_paint_list_page(cx.c, pages.data(), pages.size(), i, &list, nullptr), GLAY_OK);
    for (size_t k = 0; k < glay_paint_list_count(list); k++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, k);
      canvases += it->kind == GLAY_PAINT_CANVAS;
      if (it->kind == GLAY_PAINT_CONTEXT_END) {
        in.pop_back();
      }
      else if (it->kind == GLAY_PAINT_CONTEXT_BEGIN) {
        in.push_back(it);
      }
      else if (ids.count(glay_box_node(it->box))) { // a group with an effect is one for each page; one without is one for all
        for (const GLAY_PaintItem * around : in) {
          EXPECT_TRUE(!faint || glay_box_node(around->box) != faint || around->page == it->page) << "on page " << i + 1 << " item " << k << " of kind " << it->kind << ", phase " << it->phase << ", box " << ids[glay_box_node(it->box)] << " of page " << it->page + 1 << " in the group of page " << around->page + 1;
        }
      }
      if (it->kind != GLAY_PAINT_DECORATIONS || !it->box || glay_box_pseudo(it->box) != GLAY_PSEUDO_NONE || !ids.count(glay_box_node(it->box))) {
        continue;
      }
      double r[4] = {glay_unit_to_px(it->rect.x), glay_unit_to_px(it->rect.y), 0, 0};
      r[2] = r[0] + glay_unit_to_px(it->rect.width);
      r[3] = r[1] + glay_unit_to_px(it->rect.height);
      for (size_t n = it->node; n; n = glay_paint_list_node(list, n)->parent) {
        const GLAY_PaintNode * node = glay_paint_list_node(list, n);
        if (node->kind == GLAY_PAINT_NODE_TRANSFORM) { // (each scales or moves)
          const double * m = node->matrix.m;
          for (int a = 0; a < 4; a++) {
            r[a] = m[a % 2 ? 5 : 0] * r[a] + m[a % 2 ? 13 : 12];
          }
        }
        else if (node->kind == GLAY_PAINT_NODE_STICKY) {
          for (int a = 0; a < 4; a++) {
            r[a] += glay_unit_to_px(a % 2 ? node->fixed_y : node->fixed_x);
          }
        }
        else if (node->kind == GLAY_PAINT_NODE_CLIP) {
          const double x = glay_unit_to_px(node->rect.x), y = glay_unit_to_px(node->rect.y);
          if (node->clip_x) {
            r[0] = std::max(r[0], x), r[2] = std::min(r[2], x + glay_unit_to_px(node->rect.width));
          }
          if (node->clip_y) {
            r[1] = std::max(r[1], y), r[3] = std::min(r[3], y + glay_unit_to_px(node->rect.height));
          }
        }
      }
      if (r[2] > r[0] && r[3] > r[1]) {
        std::string & s = at[ids[glay_box_node(it->box)]];
        s += (s.empty() ? "" : " ") + std::to_string(i + 1) + ":" + num(r[0]) + "," + num(r[1]) + "+" + num(r[2] - r[0]) + "x" + num(r[3] - r[1]);
      }
    }
    EXPECT_EQ(canvases, 1u) << "page " << i + 1;
    glay_paint_list_destroy(list);
  }
  for (const auto & [id, where] : at) {
    out += (out.empty() ? "" : " | ") + id + " " + where;
  }
  return std::to_string(pages.size()) + (out.empty() ? "" : " | ") + out;
}

// "A transformed fragment that spans pages should be sliced at the page breaks and print in its entirety rather than being clipped by its originating
// page", since "the separation and transfer of page boxes should occur last" (CSS Fragmentation 4, 5.4). Both browsers have as many pages as that
// takes; Firefox shows nothing on a page before, which the text does not except.
TEST(Page, WhatIsMovedIsOnThePageItComesTo) {
  const std::string f = "<div class=f></div>", n = "<div class='n b' id=n></div>";
  const auto a = [](const std::string & style, const std::string & in = "") { return "<div class=a id=a style='" + style + "'>" + in + "</div>"; };
  struct Case {
    std::string sheet, body;
    const char * want;
  };
  for (const Case & k : std::vector<Case>{
           {"", f + a("position:relative;top:15px") + n, "2 | a 1:20,175+100x5 2:20,20+100x15 | n 2:20,20+260x40"},
           {"", f + a("position:relative;top:15px"), "2 | a 1:20,175+100x5 2:20,20+100x15"},
           {"", f + a("transform:translateY(200px)"), "3 | a 3:20,40+100x20"},
           {"", a("position:relative;top:350px") + n + "<div class='n b'></div>", "3 | a 3:20,50+100x20 | n 2:20,20+260x40"},
           {"", f + n + a("position:relative;top:-60px"), "2 | a 1:20,160+100x20 | n 2:20,20+260x40"},
           {"", a("position:relative;top:-10px"), "1 | a 1:20,20+100x10"},
           {"", f + "<div class=b></div><div class=n id=n style='margin-top:-60px'></div>", "2 | n 1:20,120+260x40"},
           {"", a("transform:translateY(20000px)"), "126 | a 126:20,20+100x20"},
           {"", f + a("transform:scale(1,40)"), "4 | a 1:20,20+100x160 2:20,20+100x160 3:20,20+100x160 4:20,20+100x70"},
           {"", f + "<div style='transform:translateY(200px)'>" + a("transform:translateY(160px)") + "</div>", "4 | a 4:20,40+100x20"},
           {"", f + "<div style='position:relative;top:200px;height:0'>" + a("") + "</div>", "3 | a 3:20,40+100x20"},
           // Each fragment of a box is moved by itself; one that is not divided is there once.
           {"", f + a("position:relative;top:15px;height:60px") + "<div class=n id=n></div>", "2 | a 1:20,175+100x5 2:20,20+100x15 2:20,35+100x40 | n 2:20,60+260x40"},
           {"", f + a("position:relative;top:15px;height:300px;contain:size"), "3 | a 2:20,35+100x145 3:20,20+100x155"},
           {"", "<div style='position:relative;top:15px;overflow:clip'>" + a("height:300px;contain:size") + "</div>",
               "2 | a 1:20,35+100x145 2:20,20+100x15 2:20,35+100x140"},
           {"", "<div style='position:relative;top:15px;overflow:clip'>" + a("height:460px;contain:size") + "</div>",
               "3 | a 1:20,35+100x145 2:20,20+100x15 2:20,35+100x145 3:20,20+100x15 3:20,35+100x140"},
           {"", f + a("position:relative;top:15px;height:60px;opacity:.5"), "2 | a 1:20,175+100x5 2:20,20+100x15 2:20,35+100x40"},
           {"", f + "<div style='opacity:.5;transform:translateY(15px)'>" + a("position:relative;height:60px") + "</div>", "2 | a 1:20,175+100x5 2:20,20+100x15 2:20,35+100x40"},
           {"html{opacity:.5}", f + a("position:relative;top:15px") + n, "2 | a 1:20,175+100x5 2:20,20+100x15 | n 2:20,20+260x40"},
           // Along the pages the areas follow each other without a gap, whatever their sizes, and across them they begin alike.
           {"@page q{size:200px 150px;margin:10px 40px}", f + a("position:relative;top:15px") + "<div class='n b' id=n style='page:q'></div>",
               "2 | a 1:20,175+100x5 2:40,10+100x15 | n 2:40,10+120x40"},
           {"@page q{size:200px;margin:20px}html{direction:rtl}", f + a("position:relative;top:15px") + "<div class='n b' id=n style='page:q'></div>",
               "2 | a 1:180,175+100x5 | n 2:20,20+160x40"},
           {"html{writing-mode:vertical-rl}", "<div style='block-size:240px'></div><div id=a style='block-size:20px;inline-size:100px;position:relative;left:-15px'></div>",
               "2 | a 1:20,20+5x100 2:265,20+15x100"},
           {"@page q{size:200px;margin:20px}html{writing-mode:vertical-rl}",
               "<div style='block-size:240px'></div><div id=a style='block-size:20px;inline-size:100px;position:relative;left:-15px'></div><div id=n style='block-size:40px;break-before:page;page:q'></div>",
               "2 | a 1:20,20+5x100 2:165,20+15x100 | n 2:140,20+40x160"},
           {"html{writing-mode:vertical-lr}", "<div style='block-size:240px'></div><div id=a style='block-size:20px;inline-size:100px;position:relative;left:15px'></div>",
               "2 | a 1:275,20+5x100 2:20,20+15x100"},
           // What makes a page of its own: a box that has a size, seen or not, and no effect.
           {"", f + a("position:relative;top:200px;visibility:hidden"), "3 | a 3:20,40+100x20"},
           {"", f + "<div style='position:relative;top:200px'></div>", "1"},
           {"", f + "<div style='position:relative;top:200px'>text</div>", "3"},
           {"", f + "<div style='overflow:clip;height:20px'>" + a("position:relative;top:200px") + "</div>", "1"},
           {"", f + a("box-shadow:0 15px 0 blue"), "1 | a 1:20,160+100x20"},
           {"", f + a("position:relative;left:200px"), "1 | a 1:220,160+60x20"},
           // What is fixed to the pages is on those too.
           {"", "<div id=n style='position:fixed;bottom:-10px;left:0;width:30px;height:30px'></div>" + f + a("position:relative;top:200px"),
               "3 | a 3:20,40+100x20 | n 1:20,160+30x20 2:20,160+30x20 3:20,160+30x20"},
       }) {
    Page p(k.body, "@page{size:300px 200px;margin:20px}html,body{margin:0}.f{height:140px}.a{height:20px;width:100px}.n{height:40px}.b{break-before:page}" + k.sheet);
    Context cx(p);
    Printed all = print(cx.c, 400, 400, 200);
    ASSERT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(painted(p, cx, all), k.want) << k.sheet << k.body;
  }
}

// "The inset properties represent insets from the respective edges of the scrollport" (CSS Positioned Layout 3, 3.4): the text has no scrollport for
// a page. The page area is it, as Chromium has it across the pages and in a fixed box; Firefox shifts nothing on pages.
TEST(Page, AStickyBoxIsHeldByItsPage) {
  const std::string f = "<div class=f></div>", n = "<div class=n id=n></div>";
  const auto a = [](const std::string & style, const std::string & in = "") { return "<div class=a id=a style='position:sticky;" + style + "'>" + in + "</div>"; };
  const auto fixed = [](const std::string & style, const std::string & in) { return "<div style='position:fixed;left:0;width:100px;" + style + "'>" + in + "</div>"; };
  struct Case {
    std::string sheet, body;
    const char * want;
  };
  for (const Case & k : std::vector<Case>{
           {"", a("left:50px"), "1 | a 1:70,20+100x20"},
           {"", a("left:10%"), "1 | a 1:46,20+100x20"},
           {"", f + f + a("left:50px"), "2 | a 2:70,140+100x20"},
           {"", "<div style='width:400px;direction:rtl'>" + a("right:0") + "</div>", "1 | a 1:180,20+100x20"},
           {"@page q{size:200px;margin:20px}", f + "<div style='width:400px;direction:rtl;page:q'>" + a("right:0") + "</div>", "2 | a 2:80,20+100x20"},
           {"", f + a("left:50px;height:60px"), "2 | a 1:70,160+100x20 2:70,20+100x40"},
           {"", f + "<div style='position:relative;top:15px'>" + a("left:50px") + "</div>", "2 | a 1:70,175+100x5 2:70,20+100x15"},
           {"", a("left:20px;width:200px", "<div id=b style='position:sticky;left:50px;width:20px;height:20px'></div>"), "1 | a 1:40,20+200x20 | b 1:70,20+20x20"},
           {"td{padding:0}", "<table style='border-spacing:0'><thead style='break-inside:avoid'><tr><td id=a style='position:sticky;left:50px;width:20px;height:20px'><td style='width:200px'><tbody><tr><td style='height:60px'><tr><td style='height:60px'><tr><td style='height:60px'></table>",
               "2 | a 1:70,20+20x20 2:70,20+20x20"},
           // Along the pages the document is one strip, and is where it starts.
           {"", "<div style='height:20px'></div>" + a("top:50px") + n, "1 | a 1:20,70+100x20 | n 1:20,60+260x40"},
           {"", "<div style='height:20px'></div>" + a("top:10%") + n, "1 | a 1:20,40+100x20 | n 1:20,60+260x40"},
           {"", f + f + a("top:50px") + n, "3 | a 2:20,140+100x20 | n 2:20,160+260x20 3:20,20+260x20"},
           {"", f + "<div style='height:30px'></div>" + a("top:200px") + n + "<div class=n></div>", "2 | a 2:20,60+100x20 | n 2:20,50+260x40"},
           {"", f + f + a("bottom:50px"), "2 | a 2:20,140+100x20"},
           {"", f + f + a("top:0;bottom:50px"), "2 | a 2:20,140+100x20"},
           // It stays in the part of its containing block on the page.
           {"", "<div style='height:20px'></div>" + a("top:150px") + f, "2 | a 1:20,160+100x20"},
           {"", "<div style='height:20px'></div>" + a("top:500px") + f, "2 | a 1:20,160+100x20"},
           {"", "<div style='height:30px'>" + a("top:50px") + "</div>" + f, "2 | a 1:20,30+100x20"},
           // In a fixed box both ways, on each page.
           {"", f + f + fixed("top:-30px;height:100px", a("top:0")), "2 | a 1:20,20+100x20 2:20,20+100x20"},
           {"", f + f + fixed("top:0;height:100px", a("top:10%")), "2 | a 1:20,36+100x20 2:20,36+100x20"},
           {"", f + f + fixed("top:0;height:200px", "<div style='height:170px'></div>" + a("bottom:0")), "2 | a 1:20,160+100x20 2:20,160+100x20"},
           {"html{writing-mode:vertical-rl}", "<div id=a style='position:sticky;top:10px;block-size:20px;inline-size:100px'></div>", "1 | a 1:260,30+20x100"},
           {"html{writing-mode:vertical-rl}", "<div id=a style='position:sticky;right:50px;block-size:20px;inline-size:100px'></div><div id=n style='block-size:140px;inline-size:40px'></div>",
               "1 | a 1:210,20+20x100 | n 1:120,20+140x40"},
           {"html{writing-mode:vertical-rl}", "<div id=a style='position:sticky;left:250px;block-size:20px;inline-size:100px'></div>", "1 | a 1:260,20+20x100"},
           // A query is answered by it.
           {"#a{container-type:scroll-state}@container scroll-state(stuck:left){#b{width:30px}}", a("left:50px", "<div id=b style='height:20px'></div>") + n,
               "1 | a 1:70,20+100x20 | b 1:70,20+30x20 | n 1:20,40+260x40"},
           {"#a{container-type:scroll-state}@container scroll-state(stuck:left){#b{width:30px}}", a("left:0", "<div id=b style='height:20px'></div>"), "1 | a 1:20,20+100x20 | b 1:20,20+100x20"},
       }) {
    Page p(k.body, "@page{size:300px 200px;margin:20px}html,body{margin:0}.f{height:140px}.a{height:20px;width:100px}.n{height:40px}" + k.sheet);
    Context cx(p);
    Printed all = print(cx.c, 400, 400, 200);
    ASSERT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(painted(p, cx, all), k.want) << k.sheet << k.body;
  }
}

// The shifts themselves: for a page and for no other result, as many as there are whatever there is room for.
TEST(Page, ThePageSaysItsStickyShifts) {
  Page p("<div id=a style='position:sticky;left:50px;height:10px;width:20px'></div><div style='position:sticky;height:10px'></div>",
      "@page{size:300px 200px;margin:20px}html,body{margin:0}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 1u) << all.error;
  GLAY_StickyShift s[4];
  size_t count = 9;
  GLAY_Error e;
  std::memset(&e, 0, sizeof e);
  ASSERT_EQ(glay_page_sticky_shifts(all.pages[0].result, nullptr, 0, &count, &e), GLAY_OK);
  EXPECT_EQ(count, 2u);
  ASSERT_EQ(glay_page_sticky_shifts(all.pages[0].result, s, 1, &count, nullptr), GLAY_OK);
  EXPECT_EQ(count, 2u);
  EXPECT_EQ(glay_box_node(glay_fragment_box(s[0].fragment)), p.el("#a"));
  EXPECT_EQ(glay_unit_to_px(s[0].x), 50);
  EXPECT_EQ(glay_unit_to_px(s[0].y), 0);
  EXPECT_EQ(glay_page_sticky_shifts(all.pages[0].result, nullptr, 1, &count, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_page_sticky_shifts(nullptr, s, 1, &count, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_page_sticky_shifts(all.pages[0].result, s, 1, nullptr, &e), GLAY_ERR_INVALID);
  GLAY_Environment env = viewport(400, 400);
  GLAY_LayoutResult * whole = nullptr;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &whole, nullptr), GLAY_OK);
  ASSERT_EQ(glay_page_sticky_shifts(whole, s, 4, &count, &e), GLAY_OK);
  EXPECT_EQ(count, 0u);
  glay_layout_result_unref(whole);
}

// A page that is there for what is moved onto it has no name and is not blank, and is one of the pages that are counted.
TEST(Page, APageForWhatIsMovedIsAPage) {
  Page p("<div style='height:140px;page:q'></div><div style='page:q;position:relative;top:200px;height:20px'></div>",
      "@page{size:300px 200px;margin:20px;@top-left{content:counter(pages)}}@page q{size:200px}@page :blank{size:100px}html,body{margin:0}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 3u) << all.error;
  EXPECT_EQ(all.passes, 2); // (the number of pages was not known)
  EXPECT_EQ(glay_unit_to_px(all.pages[0].width), 200);
  EXPECT_EQ(glay_unit_to_px(all.pages[1].width), 300);
  EXPECT_EQ(glay_unit_to_px(all.pages[2].width), 300);
  EXPECT_FALSE(all.pages[1].context.blank);
  EXPECT_EQ(all.pages[1].context.side, GMARK_CSS_PAGE_SIDE_LEFT);
  GLAY_PaintList * list = nullptr;
  const GLAY_LayoutResult * one = all.pages[0].result;
  EXPECT_EQ(glay_context_paint_list_page(cx.c, &one, 1, 1, &list, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_context_paint_list_page(cx.c, nullptr, 1, 0, &list, nullptr), GLAY_ERR_INVALID);
}

// A page's list has what is on another whose effects reach it (Chromium; Firefox cuts them at the page), and is its own list where nothing does.
TEST(Page, EffectsReachOtherPages) {
  struct Case {
    const char * style, * next;
    bool down, up;
  };
  for (const Case & k : {Case{"", "", false, false}, Case{"box-shadow:0 15px 0 blue", "", true, false}, Case{"box-shadow:0 0 0 1px blue", "", true, false},
           Case{"outline:10px solid blue", "", true, false}, Case{"outline:0 solid blue;outline-offset:1px", "", true, false}, Case{"outline-width:10px", "", false, false},
           Case{"filter:blur(2px)", "", true, false}, Case{"border-image-outset:1", "", true, false}, Case{"", "box-shadow:0 0 3px blue", false, true},
           Case{"font:20px/20px Ahem;text-shadow:0 1px blue", "", true, false}, Case{"font:60px/20px Ahem", "", true, false}}) {
    Page p(std::string("<div style='height:140px'></div><div style='height:20px;") + k.style + "'>X</div><div style='height:40px;break-before:page;" + k.next + "'></div>",
        "@page{size:300px 200px;margin:20px}html,body{margin:0;font:10px/20px Ahem}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 2u) << all.error << k.style;
    const GLAY_LayoutResult * pages[] = {all.pages[0].result, all.pages[1].result};
    for (size_t i = 0; i < 2; i++) {
      GLAY_PaintList * list = nullptr;
      size_t others = 0;
      ASSERT_EQ(glay_context_paint_list_page(cx.c, pages, 2, i, &list, nullptr), GLAY_OK);
      for (size_t n = 0; n < glay_paint_list_count(list); n++) {
        others += glay_paint_list_item(list, n)->page != i;
      }
      EXPECT_EQ(others != 0, i ? k.down : k.up) << k.style << k.next << " on page " << i + 1;
      glay_paint_list_destroy(list);
    }
  }
}

// A box a table row contains is painted through the row's transform on a page that has no fragment of the row too, though nothing of the row's page
// reaches it: the list has the row's page for the chain.
TEST(Page, ABoxPastItsRowKeepsTheRowsTransform) {
  for (const char * part : {"#r{transform:translate(1px)}", "#g{transform:translate(1px)}"}) {
    Page p("<table style='border-spacing:0;width:100px'><tbody id=g><tr id=r><td style='padding:0'><div id=a></div><div id=p></div></td></tr></tbody></table>",
        std::string("@page{size:300px 200px;margin:0}html,body{margin:0}#a,#p{background:red}#a{height:30px}#p{position:absolute;top:0;width:5px;height:450px}") + part);
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 3u) << all.error << part;
    const GLAY_LayoutResult * pages[] = {all.pages[0].result, all.pages[1].result, all.pages[2].result};
    for (size_t i = 0; i < 3; i++) {
      GLAY_PaintList * list = nullptr;
      size_t own = 0;
      ASSERT_EQ(glay_context_paint_list_page(cx.c, pages, 3, i, &list, nullptr), GLAY_OK);
      for (size_t n = 0; n < glay_paint_list_count(list); n++) {
        const GLAY_PaintItem * it = glay_paint_list_item(list, n);
        if (it->kind != GLAY_PAINT_DECORATIONS || it->page != i || glay_box_node(it->box) != p.el("#p")) {
          continue;
        }
        bool transformed = false;
        for (size_t at = it->node; at; at = glay_paint_list_node(list, at)->parent) {
          transformed = transformed || glay_paint_list_node(list, at)->kind == GLAY_PAINT_NODE_TRANSFORM;
        }
        EXPECT_TRUE(transformed) << part << " page " << i + 1;
        own++;
      }
      EXPECT_EQ(own, 1u) << part << " page " << i + 1;
      glay_paint_list_destroy(list);
    }
  }
}

// What goes past a page is stopped by a clip along the pages, and by no other: a box that clips across them lets it go on.
TEST(Page, AClipAcrossThePagesLetsContentPast) {
  struct Case {
    const char * style;
    bool down;
  };
  for (const Case & k : {Case{"", true}, Case{"overflow-x:clip", true}, Case{"overflow-y:clip", false}, Case{"overflow:clip", false}, Case{"overflow:hidden", false}}) {
    Page p(std::string("<main style='") + k.style + "'><div style='height:140px'></div><div style='height:20px;position:relative;top:15px'></div>"
            "<div style='height:40px;break-before:page'></div></main>",
        "@page{size:300px 200px;margin:20px}html,body{margin:0}main{display:block}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 2u) << all.error << k.style;
    const GLAY_LayoutResult * pages[] = {all.pages[0].result, all.pages[1].result};
    GLAY_PaintList * list = nullptr;
    size_t others = 0;
    ASSERT_EQ(glay_context_paint_list_page(cx.c, pages, 2, 1, &list, nullptr), GLAY_OK);
    for (size_t n = 0; n < glay_paint_list_count(list); n++) {
      others += glay_paint_list_item(list, n)->page != 1;
    }
    EXPECT_EQ(others != 0, k.down) << k.style;
    glay_paint_list_destroy(list);
  }
}

// A box in the other writing mode that a transform moves past its page is laid out on the page added for that at the size it has, not at
// that of a containing block with nothing left to lay.
TEST(Page, AnOrthogonalBoxKeepsItsSizeOnTheNextPage) {
  Page p("<div id=a style='transform:translate(12px,5px);writing-mode:sideways-lr'>XXX XXX XXX XXX XXX XXX XXX XXX XXX XXX XXX</div>",
      "@page{size:300px 200px;margin:0}html,body{margin:0;font:10px/20px Ahem}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 2u) << all.error;
  EXPECT_EQ(placed(p, all), "a 1:0,0+60x200 2:0,-200+60x200");
}

// A float in the other writing mode is cut at its page's end and goes on, where any other monolith moves to the next page.
TEST(Page, AnOrthogonalFloatIsCutAtItsPagesEnd) {
  struct Case {
    const char * style, * want;
  };
  for (const Case & k : {Case{"writing-mode:vertical-rl", "a 1:0,180+30x60 2:0,-20+30x60"}, Case{"contain:size", "a 2:0,0+30x60"}}) {
    Page p(std::string("<div style='height:180px'></div><div><div id=a style='float:left;width:30px;height:60px;") + k.style + "'></div></div>",
        "@page{size:300px 200px;margin:0}html,body{margin:0}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 2u) << all.error << k.style;
    EXPECT_EQ(placed(p, all), k.want) << k.style;
  }
}

// A box that cuts its content off is divided on paged media, in the columns of a page too, and nowhere else in columns.
TEST(Page, AHiddenBoxInTheColumnsOfAPageIsDivided) {
  Page p("<div id=m style='columns:2;column-gap:0'><div id=a style='overflow:hidden'><div style='height:60px'></div><div style='height:60px'></div></div></div>",
      "@page{size:300px 200px;margin:0}html,body{margin:0}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 1u) << all.error;
  EXPECT_EQ(placed(p, all), "a 1:0,0+150x60 1:150,0+150x60 | m 1:0,0+300x60");
}

// So is one that is a table cell, a float or a positioned box, whoever asks whether it is divided: filling the columns, balancing them,
// and at a break forced in it. Both pinned browsers divide a float and a positioned box so. A cell at the very top of a column Chromium
// keeps whole, which one px lower it does not, and Firefox divides no table in columns: a cell here is as any box (design.md, section 16).
TEST(Page, ACellAFloatOrAPositionedBoxThatCutsItsContentOffIsDividedInTheColumnsOfAPage) {
  const std::string kids = "<div style='height:60px'></div><div style='height:60px'></div>";
  const std::string forced = "<div style='height:20px'></div><div style='height:20px;break-before:column'></div>";
  struct Case {
    const char * what;
    std::string open, close;
  };
  const Case cases[] = {
      {"a cell", "<table><tr><td id=a style='overflow:hidden'>", "</td></tr></table>"},
      {"a float", "<div id=a style='float:left;width:150px;overflow:hidden'>", "</div>"},
      {"a positioned box", "<div style='position:relative;height:120px'><div id=a style='position:absolute;top:0;width:150px;overflow:hidden'>", "</div></div>"},
  };
  for (const Case & k : cases) {
    struct Way {
      const char * columns;
      const std::string & content;
      const char * want;
    };
    for (const Way & w : {Way{"height:100px;column-fill:auto", kids, "a 1:0,0+150x100 1:150,0+150x20"}, Way{"", kids, "a 1:0,0+150x60 1:150,0+150x60"},
             Way{"height:100px;column-fill:auto", forced, "a 1:0,0+150x100 1:150,0+150x20"}}) {
      Page p("<div style='columns:2;column-gap:0;" + std::string(w.columns) + "'>" + k.open + w.content + k.close + "</div>",
          "@page{size:300px 200px;margin:0}html,body{margin:0}table{border-spacing:0;width:150px}td{padding:0;vertical-align:top}");
      Context cx(p);
      Printed all = print(cx.c);
      ASSERT_EQ(all.pages.size(), 1u) << all.error << k.what << w.columns;
      EXPECT_EQ(placed(p, all), w.want) << k.what << " " << w.columns << " " << w.content;
    }
  }
}

// And so it is where the columns are laid out outside any fragmentainer, to size what holds them: a cell's row, a flex or grid item, a box
// that is shrunk to fit. The box is as high with `overflow` as without it.
TEST(Page, TheColumnsAPageMeasuresDivideABoxThatCutsItsContentOff) {
  const std::string kids = "<div style='height:60px'></div><div style='height:60px'></div>";
  struct Case {
    const char * what;
    std::string open, close;
  };
  const Case cases[] = {
      {"a block", "<div id=a>", "</div>"},
      {"a cell", "<table><tr><td id=a>", "</td></tr></table>"},
      {"a cell of a table in a cell", "<table><tr><td id=a><table><tr><td>", "</td></tr></table></td></tr></table>"},
      {"an item of a flex column", "<div id=a style='display:flex;flex-direction:column'><div>", "</div></div>"},
      {"an item of a flex row", "<div id=a style='display:flex'><div style='width:150px'>", "</div></div>"},
      {"a grid item", "<div id=a style='display:grid;grid-template-columns:150px'><div>", "</div></div>"},
      {"an inline block", "<div id=a style='line-height:0'><span style='display:inline-block;width:150px;vertical-align:top'>", "</span></div>"},
      {"a float", "<div id=a style='display:flow-root'><div style='float:left;width:150px'>", "</div></div>"},
      {"a positioned box", "<div id=a style='position:relative'><div style='position:absolute;top:0;width:150px'>", "</div></div>"},
      {"balanced columns", "<div id=a style='columns:2;column-gap:0'><div style='break-inside:avoid'>", "</div></div>"},
  };
  for (const Case & k : cases) {
    std::string at[2];
    for (int cut = 0; cut < 2; cut++) {
      Page p(k.open + "<div style='columns:2;column-gap:0'><div" + (cut ? " style='overflow:hidden'>" : ">") + kids + "</div></div>" + k.close +
              "<div id=m style='height:1px'></div>",
          "@page{size:300px 400px;margin:0}html,body{margin:0}table{border-spacing:0;width:150px}td{padding:0;vertical-align:top}");
      Context cx(p);
      Printed all = print(cx.c);
      ASSERT_EQ(all.pages.size(), 1u) << all.error << k.what;
      at[cut] = placed(p, all);
    }
    EXPECT_EQ(at[1], at[0]) << k.what;
  }
}

// What was laid out for pages is not what is laid out for anything else, and the other way round, though the boxes are the same ones and
// nothing of a fragmentainer was read of them.
TEST(Page, WhatWasLaidOutForPagesIsNotReusedOutsideThemNorTheOtherWayRound) {
  Page p("<table><tr><td><div style='columns:2;column-gap:0'><div id=a style='overflow:hidden'><div style='height:60px'></div>"
         "<div style='height:60px'></div></div></div></td></tr></table><div id=m style='height:1px'></div>",
      "@page{size:300px 400px;margin:0}html,body{margin:0}table{border-spacing:0;width:150px}td{padding:0;vertical-align:top}");
  Context cx(p);
  auto flowed = [&] {
    const GLAY_Environment env = viewport(300, 400);
    Printed screen;
    GLAY_Page page{};
    EXPECT_EQ(glay_context_layout(cx.c, &env, &page.result, nullptr), GLAY_OK);
    screen.pages.push_back(page);
    return placed(p, screen);
  };
  const std::string whole = "a 1:0,0+75x120 | m 1:0,120+300x1";
  EXPECT_EQ(flowed(), whole);
  Printed first = print(cx.c);
  ASSERT_EQ(first.pages.size(), 1u) << first.error;
  EXPECT_EQ(placed(p, first), "a 1:0,0+75x60 1:75,0+75x60 | m 1:0,60+300x1");
  EXPECT_EQ(flowed(), whole);
}

// A forced break in a table in columns ends a column and no page, on a page too: every page ends, and the table is no higher than on a screen,
// where what holds the columns is measured for it as where it is not.
TEST(Page, AForcedColumnBreakInATableDoesNotMakeItEndless) {
  const std::string kids = "<div style='height:20px'></div><div id=b style='height:20px;break-before:column'></div><div style='height:20px'></div>";
  const std::string cols = "<div id=a style='columns:2;column-gap:0'><table><tr><td>" + kids + "</td></tr></table></div>";
  struct Case {
    const char * what;
    std::string open, close;
  };
  const Case cases[] = {
      {"a block", "<div>", "</div>"},
      {"a cell", "<table><tr><td>", "</td></tr></table>"},
      {"an item of a flex column", "<div style='display:flex;flex-direction:column'><div>", "</div></div>"},
      {"an item of a flex row", "<div style='display:flex'><div style='width:150px'>", "</div></div>"},
      {"a grid item", "<div style='display:grid;grid-template-columns:150px'><div>", "</div></div>"},
      {"an inline block", "<div style='line-height:0'><span style='display:inline-block;width:150px;vertical-align:top'>", "</span></div>"},
  };
  for (const Case & k : cases) {
    Page p(k.open + cols + k.close + "<div id=m style='height:1px'></div>",
        "@page{size:300px 400px;margin:0}html,body{margin:0}table{border-spacing:0;width:150px}td{padding:0;vertical-align:top}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 1u) << all.error << k.what;
    EXPECT_NE(placed(p, all).find(",0+150x20 | m 1:0,60+300x1"), std::string::npos) << k.what << ": " << placed(p, all);
  }
}

// Columns filled in turn on a page are as high as there is room for once there is a second one, to the page's end or their `max-height`; with one
// column they are as high as what is in it (both browsers).
TEST(Page, ColumnsFilledInTurnWithASecondColumnAreAsHighAsThereIsRoom) {
  const std::string two = "<div style='height:40px'></div><div style='height:30px;break-before:column'></div>";
  struct Case {
    const char * what;
    const char * style;
    std::string kids;
    const char * after;
  };
  const Case cases[] = {
      {"to the page's end", "", two, "m 2:0,0+300x1"},
      {"to a max-height", "max-height:150px", two, "m 1:0,150+300x1"},
      {"to the page's end before a larger max-height", "max-height:500px", two, "m 2:0,0+300x1"},
      {"to a max-height over a smaller min-height", "max-height:150px;min-height:60px", two, "m 1:0,150+300x1"},
      {"one column", "max-height:150px", "<div style='height:40px'></div><div style='height:30px'></div>", "m 1:0,70+300x1"},
      {"a break with nothing after it", "max-height:150px", "<div style='height:40px;break-after:column'></div>", "m 1:0,40+300x1"},
  };
  for (const Case & k : cases) {
    Page p("<div style='columns:2;column-gap:0;column-fill:auto;" + std::string(k.style) + "'>" + k.kids + "</div><div id=m style='height:1px'></div>",
        "@page{size:300px 400px;margin:0}html,body{margin:0}");
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(placed(p, all), k.after) << all.error << k.what;
  }
}

// One that is positioned from the initial containing block is divided between pages as any is.
TEST(Page, APositionedBoxOfTheInitialContainingBlockThatCutsItsContentOffIsDividedBetweenPages) {
  Page p("<div id=a style='position:absolute;top:150px;width:50px;overflow:hidden'><div style='height:40px'></div><div style='height:40px'></div></div>",
      "@page{size:300px 200px;margin:0}html,body{margin:0}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 2u) << all.error;
  EXPECT_EQ(placed(p, all), "a 1:0,150+50x50 2:0,0+50x30");
}

// A repeated header with no room for the first row of the body goes with it to the next page, unless a caption is above the table on
// this one: then both pinned browsers leave the header under the caption.
TEST(Page, AHeaderUnderACaptionStaysWithoutItsRows) {
  struct Case {
    const char * caption, * want;
  };
  for (const Case & k : {Case{"", "b 2:0,20+200x40 | h 2:0,0+200x20"}, Case{"<caption style='height:20px'></caption>", "b 2:0,20+200x40 | h 1:0,170+200x20 2:0,0+200x20"},
           Case{"<caption></caption>", "b 2:0,20+200x40 | h 1:0,170+200x20 2:0,0+200x20"},
           Case{"<caption style='caption-side:bottom;height:20px'></caption>", "b 2:0,20+200x40 | h 2:0,0+200x20"}}) {
    const bool top = std::string(k.caption).find("bottom") == std::string::npos && *k.caption;
    const std::string before = top && std::string(k.caption).find("height") != std::string::npos ? "150px" : "170px";
    Page p("<div style='height:" + before + "'></div><table>" + k.caption + "<thead><tr><td id=h style='height:20px'></td></tr></thead>"
            "<tbody><tr><td id=b><div style='height:40px;contain:size'></div></td></tr></tbody></table>",
        "@page{size:400px 200px;margin:0}html,body{margin:0}thead{break-inside:avoid}table{border-spacing:0;width:200px}td,caption{padding:0}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 2u) << all.error << k.caption;
    EXPECT_EQ(placed(p, all), k.want) << k.caption;
  }
}

// What a page's end sliced is placed whole on the next one, as much higher as was shown, and painted from its container's start on:
// under a repeated header nothing of what the page before showed is painted over it. Neither pinned browser draws that twice.
TEST(Page, WhatWasShownOfASliceIsNotPaintedOverTheRepeatedHeader) {
  Page p("<table><thead><tr><td id=h style='height:20px'></td></tr></thead><tbody><tr><td><div id=a style='contain:size;height:230px;background:red'></div></td></tr></tbody></table>",
      "@page{size:400px 200px;margin:0}html,body{margin:0}thead{break-inside:avoid}table{border-spacing:0;width:200px}td{padding:0}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 2u) << all.error;
  GLAY_PaintList * list = nullptr;
  GLAY_Error e;
  const GLAY_LayoutResult * pages[] = {all.pages[0].result, all.pages[1].result};
  ASSERT_EQ(glay_context_paint_list_page(cx.c, pages, 2, 1, &list, &e), GLAY_OK) << e.message;
  int painted = 0;
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    if (!it->fragment || !it->box || glay_box_node(it->box) != p.el("#a")) {
      continue;
    }
    double top = -1000;
    for (size_t n = it->node; n; n = glay_paint_list_node(list, n)->parent) {
      const GLAY_PaintNode * node = glay_paint_list_node(list, n);
      if (node->kind == GLAY_PAINT_NODE_CLIP && node->clip_y) {
        top = std::max(top, glay_unit_to_px(node->rect.y));
      }
    }
    EXPECT_EQ(top, 20) << "item " << i;
    painted++;
  }
  EXPECT_GT(painted, 0);
  glay_paint_list_destroy(list);
}

// What of the page before reaches this one is in one group with this page's fragment where the only effect is `mix-blend-mode`, as in both
// pinned browsers, which do not blend the two with each other. With `opacity` or a `filter` they differ, and each fragment has its own group
// (CSS Fragmentation 3, 5.5).
TEST(Page, BlendingAloneIsOneGroupOverThePages) {
  struct Case {
    const char * effect;
    int groups;
  };
  for (const Case & k : {Case{"mix-blend-mode:multiply", 1}, Case{"mix-blend-mode:difference", 1}, Case{"opacity:.5", 2}, Case{"opacity:.5;mix-blend-mode:multiply", 2},
           Case{"filter:blur(1px)", 2}, Case{"opacity:.5;filter:blur(1px)", 2}, Case{"clip-path:inset(0)", 2}, Case{"translate:1px", 2}}) {
    Page p("<div id=w><div style='height:180px'></div><div style='position:relative;top:40px;height:20px;background:blue'></div>"
           "<div style='height:100px;background:red'></div></div>",
        std::string("@page{size:400px 200px;margin:0}html,body{margin:0}#w{") + k.effect + "}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 2u) << all.error;
    const GLAY_LayoutResult * pages[] = {all.pages[0].result, all.pages[1].result};
    GLAY_PaintList * list = nullptr;
    GLAY_Error e;
    ASSERT_EQ(glay_context_paint_list_page(cx.c, pages, 2, 1, &list, &e), GLAY_OK) << e.message;
    int groups = 0;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      groups += it->kind == GLAY_PAINT_CONTEXT_BEGIN && it->box && glay_box_node(it->box) == p.el("#w");
    }
    EXPECT_EQ(groups, k.groups) << k.effect;
    glay_paint_list_destroy(list);
  }
}

// The margin after what is left of a line that no page holds is cut, as it is after what is left of a sliced box: nothing is placed
// after the last slice, and the break adjoins the margin. Both pinned browsers.
TEST(Page, TheMarginAfterASlicedLineIsCut) {
  struct Case {
    const char * first, * want;
  };
  for (const Case & k : {Case{"<div><span id=a style='display:inline-block;vertical-align:top;width:50px;height:250px'></span></div>",
                             "a 1:0,0+50x250 2:0,-200+50x250 | d 2:0,50+400x10"},
           // (What fills its page exactly, but for what is under the baseline, leaves only that.)
           Case{"<div><span id=a style='display:inline-block;width:50px;height:200px'></span></div>", "a 1:0,0+50x200 2:0,-200+50x200 | d 2:0,7+400x10"},
           Case{"<div id=a style='contain:size;height:250px'></div>", "a 1:0,0+400x250 2:0,-200+400x250 | d 2:0,50+400x10"}}) {
    Page p(std::string(k.first) + "<div id=d style='margin-top:40px;height:10px'></div>", "@page{size:400px 200px;margin:0}html,body{margin:0}body{font:10px/20px Ahem}");
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.pages.size(), 2u) << all.error << k.first;
    EXPECT_EQ(placed(p, all), k.want) << k.first;
  }
}

// A break a table asks for before or after itself is outside its captions, not between them and its rows.
TEST(Page, ATablesForcedBreaksAreOutsideItsCaptions) {
  struct Case {
    const char * style, * want;
  };
  for (const Case & k : {Case{"break-before:page", "c 2:0,0+200x20 | d 1:0,0+400x10 | h 2:0,20+200x20"},
           Case{"break-after:page", "c 1:0,10+200x20 | d 1:0,0+400x10 | h 1:0,30+200x20"}}) {
    for (const char * side : {"top", "bottom"}) {
      Page p(std::string("<div id=d style='height:10px'></div><table style='") + k.style + "'><caption id=c style='height:20px;caption-side:" + side +
              "'></caption><tr><td id=h style='height:20px'></td></tr></table><div style='height:10px'></div>",
          "@page{size:400px 200px;margin:0}html,body{margin:0}table{border-spacing:0;width:200px}td,caption{padding:0}");
      Context cx(p);
      Printed all = print(cx.c);
      ASSERT_EQ(all.pages.size(), 2u) << all.error << k.style << side;
      std::string want = k.want;
      if (std::string(side) == "bottom") {
        want = std::string(k.style) == "break-before:page" ? "c 2:0,20+200x20 | d 1:0,0+400x10 | h 2:0,0+200x20" : "c 1:0,30+200x20 | d 1:0,0+400x10 | h 1:0,10+200x20";
      }
      EXPECT_EQ(placed(p, all), want) << k.style << side;
    }
  }
}

// What cannot be paged yet is refused by the slice that builds it.
// CSS Generated Content for Paged Media 3, 1.1 and 1.2, whose own examples some of these are; no browser has any of it.
TEST(Page, NamedStringsAndRunningElements) {
  struct Case {
    const char * sheet, * body, * want;
  };
  // The four readings of a name, on pages that set it not at all, once, twice, not at all, and once after something else.
  const char * const names = "<p></p><h2 style='break-before:page'>A</h2><h2 style='break-before:page'>B</h2><h2>C</h2><p style='break-before:page'></p>"
                             "<p style='break-before:page;height:9px'></p><h2>D</h2>";
  for (const Case & k : std::vector<Case>{
           {"h2{string-set:t content()}@page{@top-left{content:string(t)}}", names, "[] [A] [B] [C] [D]"},
           // (The figures of the section: "first ... If there is no assignment on the page, the entry value is used".)
           {"h2{string-set:t content()}@page{@top-left{content:string(t,first)}@top-center{content:string(t,start)}@top-right{content:string(t,last)}@bottom-left{content:string(t,first-except)}}", names,
               "[][][][] [A][A][A][] [B][B][C][] [C][C][C][C] [D][C][D][]"},
           // The first and the last verse of a page, of verses that go on over the break, set on inline boxes: page 2 begins in verse 2.
           {"body{font:100px/200px Ahem;orphans:1;widows:1}b{string-set:v attr(id)}@page{@top-left{content:string(v,first)'-'string(v,last)}@top-right{content:string(v,start)}}",
               "<b id=v1>X</b> <b id=v2>X<br>X<br>X</b><br><b id=v3>X</b>", "[v1-v2][v1] [v3-v3][v2]"},
           // A telephone book's names: of the last entry that begins on the page, though it goes on over the break.
           {"dt{string-set:n content()}dd{height:150px;margin:0}dt{height:20px}@page{margin:0;@top-left{content:string(n)' - 'string(n,last)}}",
               "<dl style='margin:0'><dt>Abel<dd><dt>Baker<dd><dt>Cole<dd><dt>Dent<dd></dl>", "[Abel - Cole] [Dent - Dent]"},
           {"h1{string-set:header content(before) ':' content(text)}h1::before{content:'Chapter ' counter(chapter)}h1{counter-increment:chapter}@page{@top-left{content:string(header)}}",
               "<h1> Loomings\n </h1>", "[Chapter 1:Loomings]"},
           {"h1{string-set:a content(first-letter), b content(after) '!'}h1::after{content:'end'}@page{@top-left{content:string(a)}@top-right{content:string(b)}}", "<h1>&ldquo;To be&rdquo;</h1>",
               "[\u201cT][end!]"},
           // "determined as if 'white-space: normal' had been set": and what is in no box is no text, and a line break is a space.
           {"p{white-space:pre;string-set:t content()}i{display:none}@page{@top-left{content:'<' string(t) '>'}}", "<p>  a \n\t b<i>x</i><br>c<span> d</span>e<div>f</div></p>", "[<a b c de>]"},
           {"section{string-set:t contents}@page{@top-left{content:'<' string(t) '>'}}", "<section>a<div>b</div>c</section>", "[<a b c>]"},
           // "Assigned at the point when the content box of the element is first created (or would have been created if the element's display value is none)".
           {"title{string-set:t content()}@page{@top-left{content:string(t)}}", "<p></p><title>Moby</title><p style='break-before:page'></p>", "[Moby] [Moby]"},
           {"u{display:none;string-set:t attr(id)}@page{@top-left{content:string(t)}}", "<p></p><u id=a></u><p style='break-before:page'></p><p style='break-before:page'></p><u id=b></u>", "[a] [a] [b]"},
           {"u{display:none;string-set:t attr(id)}@page{@top-left{content:string(t)}}", "<p style='height:500px'></p><u id=a></u><p></p>", "[] [a]"},
           {"u{display:none;string-set:t attr(id)}@page{@top-left{content:string(t)}}", "<p>X<u id=a></u></p><p style='break-before:page'><u id=b></u>X</p>", "[a] [b]"},
           {"i{string-set:t attr(id)}@page{@top-left{content:string(t)}}", "<p>X<i id=a></i></p><p style='break-before:page'><i id=b></i>X</p>", "[a] [b]"},
           {"div{display:contents;string-set:t attr(id)}@page{@top-left{content:string(t)}}", "<p></p><div id=a><p style='break-before:page'></p></div>", "[] [a]"},
           {"p{string-set:t 'a', t 'b', s 'c'}@page{@top-left{content:string(t) string(t,last) string(s) string(none-such) '.'}}", "<p></p>", "[abc.]"},
           // Counters are as they are at the element; the page's where the document has none of the name.
           {"p{counter-increment:n;string-set:t counter(n) '/' counters(n,'.',upper-roman) '/' counter(page) '/' counter(pages)}@page{@top-left{content:string(t)}}",
               "<p></p><p style='break-before:page'></p><div style='break-before:page'></div>", "[1/I/1/3] [2/II/2/3] [2/II/2/3]"},
           // CSS Generated Content 3: no effect on the descendants of an element with style containment.
           {"p{string-set:t attr(id)}@page{@top-left{content:string(t,last)}}", "<p id=a></p><div style='contain:style'><p id=b></p></div>", "[a]"},
           {"h1{position:running(header)}@page{@top-left{content:element(header)}}", "<h1>A <i>b</i></h1><p></p><p style='break-before:page'></p><h1>C</h1>", "[A b] [C]"},
           {"h1{position:running(h)}@page{@top-left{content:element(h)}@top-center{content:element(h,start)}@top-right{content:element(h,last)}@bottom-left{content:element(h,first-except)}}",
               "<h1>A</h1><p></p><h1>B</h1><p style='break-before:page'>.</p><h1>C</h1><p style='break-before:page'></p>", "[A][A][B][] [C][B][C][] [C][C][C][C]"},
           // Its counters are those of its place in the document, and those of the page it is shown on.
           {"h1{position:running(h);counter-increment:c}h1::before{content:counter(c) '. '}h1::after{content:' ' counter(page) '/' counter(pages)}p::before{content:counter(c)}@page{@top-left{content:element(h)}}",
               "<h1>A</h1><p></p><p style='break-before:page'></p><h1>B</h1><p></p>", "[1. A 1/2] [2. B 2/2]"},
           // The texts of its pseudo-elements, and of its marker, which a string has too.
           {"li{position:running(h);string-set:t content(marker) '-' content(before) '-' content(after)}li::before{content:'b' counter(list-item)}li::after{content:'a'}@page{@top-left{content:string(t) ' ' string(t,last)}}",
               "<ol><li>A</li><li>B</li></ol><p></p>", "[1.-b1-a 2.-b2-a]"},
           {"li{position:running(h);string-set:t content(marker)}li::marker{content:open-quote counter(list-item) 'm'}p::before{content:open-quote}p{string-set:t content(before)}@page{@top-left{content:string(t) ' ' string(t,last)}}",
               "<ol><li>A</li></ol><p></p>", "[\u201c1m \u2018]"},
           {"ol{list-style-type:decimal}ol{display:block}li{position:running(h);string-set:t content(marker)}ol{counter-reset:reversed(list-item)}@page{@top-left{content:string(t) ' ' string(t,last)}}", "<ol><li>A</li><li>B</li><li>C</li></ol><p></p>", "[3. 1.]"},
           // A pseudo-element is one as an element is, with its counters and quotes counted where it is.
           {"h1{counter-increment:c}h1::before{position:running(h);counter-increment:d;content:counter(c) '. ' counter(page) open-quote}h1::after{content:counter(d) close-quote}h1{string-set:t content(after)}@page{@top-left{content:element(h)}@top-center{content:string(t)}}",
               "<h1>A</h1><h1 style='break-before:page'>B</h1>", "[1. 1\u201c][1\u201d] [2. 2\u201c][1\u201d]"},
           {"h1::before{position:running(h);content:attr(id)}@page{@top-left{content:element(h)}@top-center{content:element(h,start)}@top-right{content:element(h,last)}}",
               "<p>x</p><h1 id=a>A</h1><h1 id=b style='break-before:page'>B</h1><h1 id=c>C</h1>", "[a][][a] [b][b][c]"},
           {"h1{position:running(h)}h1::after{position:running(k);content:'k'}div{display:contents}div::before{position:running(j);content:'j'}@page{@top-left{content:element(h)}@top-center{content:element(k)}@top-right{content:element(j)}}",
               "<h1>A</h1><div>B</div>", "[A][k][j]"},
           {"i{float:footnote}i::footnote-call{position:running(h);content:'c' counter(footnote)}@page{@top-left{content:element(h)}}", "<p>X<i>n</i></p>", "[c1]"},
           {"p::before{position:running(h);display:flex;content:'f'}@page{@top-left{content:element(h)}}", "<p>X</p>", "[f]"},
           // So is the root, which leaves an empty page; and a string can be set on one with no box.
           {"html{position:running(h);counter-increment:c}body::after{content:counter(c) counter(page)}@page{@top-left{content:element(h)}}", "X<b>Y</b>", "[XY11]"},
           {"html{display:none;string-set:t 'x' attr(id)}@page{@top-left{content:string(t)}}", "X", "[x]"},
           {"h1{position:running(h)}b{string-set:t content()}u{position:running(u)}@page{@top-left{content:element(h)}@top-center{content:string(t) element(u)}@top-right{content:string(t)}@bottom-left{content:element(u)}}",
               "<h1>A<b>B</b><u>C</u></h1><p></p>", "[AB][B][C]"},
           {"h1{position:running(h)}@page{@top-left{content:element(h)}}", "<h1>A<table><tr><td>B</table><div style='float:left'>C</div><span style='position:absolute'>D</span></h1><p></p>", "[ABCD]"},
       }) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(words(all), k.want) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(words(again), k.want) << k.sheet << k.body;
    for (const GLAY_Page & page : again.pages) {
      EXPECT_TRUE(page.stands || strstr(k.sheet, "footnote")) << k.sheet << k.body; // (one with footnotes is laid out again)
    }
  }
}

// The pages of web-platform-tests (css/css-gcpm, string-set-001 to -012 and using-strings-001 to -005), which are judged by eye: each says what its running head is.
TEST(Page, NamedStringsAreWhatTheirTestsSay) {
  struct Case {
    const char * name, * set, * shown, * body, * want;
  };
  const char * const title = "<h1 title='Hello, World'>Chapter Title</h1><p>P</p>";
  const std::string s6 = "<h2 id=s1>Section One</h2><h2 id=s2>Section Two</h2><h2 id=s3>Section Three</h2><h2 id=s4>Section Four</h2><p>P</p><h2 id=s5>Section Five</h2><h2 id=s6>Section Six</h2>";
  for (const Case & k : std::vector<Case>{
           {"string-set-001", "h1{string-set:title 'hello, world'}", "string(title)", title, "[hello, world]"},
           {"string-set-002", "h1{string-set:title content()}", "string(title)", title, "[Chapter Title]"},
           {"string-set-003", "h1{string-set:title content(text)}", "string(title)", title, "[Chapter Title]"},
           {"string-set-004", "h1{string-set:title content(first-letter)}", "string(title)", title, "[C]"},
           {"string-set-005", "h1{string-set:title counter(page)}", "string(title)", title, "[1]"},
           {"string-set-006", "h1{string-set:title content(before)}h1::before{content:'before-'}", "string(title)", title, "[before-]"},
           {"string-set-007", "h1{string-set:title content(after)}h1::after{content:'-after'}", "string(title)", title, "[-after]"},
           {"string-set-008", "h1{string-set:left content(), right content(), center content(first-letter)}", "string(left) string(center) string(right)", title, "[Chapter TitleCChapter Title]"},
           {"string-set-009", "h1{string-set:title counter(page) ' of ' counter(pages)}", "string(title)", title, "[1 of 1]"},
           {"string-set-010", "h1{string-set:title content();display:none}", "string(title)", title, "[Chapter Title]"},
           {"string-set-011", "h1{string-set:title content();display:none}#d2{page-break-before:always}", "string(title)", "<h1>Chapter One Title</h1><p>P</p><div id=d2><h1>Chapter Two Title</h1><p>Q</p></div>",
               "[Chapter One Title] [Chapter Two Title]"},
           {"string-set-012", "h1{string-set:header attr(title)}", "string(header)", title, "[Hello, World]"},
           {"using-strings-001", "h2{string-set:section content()}", "string(section)", s6.c_str(), "[Section One]"},
           {"using-strings-002", "h2{string-set:section content()}", "string(section,last)", s6.c_str(), "[Section Six]"},
           {"using-strings-003", "h2{string-set:section content()}#s2{page-break-before:always}#s4{page-break-after:always}body::before{content:'P';display:block}", "string(section,start)", s6.c_str(),
               "[] [Section Two] [Section Four]"},
           {"using-strings-004", "#s1{string-set:title content()}#s2,#s3,#s4{page-break-before:always}", "string(title,first-except)", s6.c_str(), "[] [Section One] [Section One] [Section One]"},
           {"using-strings-005", "h2{string-set:title content()}#s2,#s4{page-break-before:always}", "string(title,last)", s6.c_str(), "[Section One] [Section Three] [Section Six]"},
       }) {
    Page p(k.body, std::string(k.set) + "h1,h2,p{margin:0;font:10px/10px Ahem}@page{size:800px;@top-center{content:" + k.shown + "}}");
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.name;
    EXPECT_EQ(words(all), k.want) << k.name;
  }
}

// Of an element with no box the text may be on the next page though the box before it is at its end on this one, and one that comes after it is there.
TEST(Page, ANamedStringOfAnElementWithNoBoxIsWhereItsTextIs) {
  Page p("<p style='break-after:page'></p><div id=a>X</div><u>Y</u>", "div{display:contents;string-set:t attr(id)}u{position:absolute;top:0}@page{@top-left{content:string(t)}}");
  Context cx(p);
  EXPECT_EQ(words(print(cx.c)), "[] [a]");
}

// It makes no room where it was, and is laid out in the margin box; in a layout that is not in pages it is where it was, as in both pinned browsers.
TEST(Page, ARunningElementIsOutOfTheFlow) {
  Page p("<div id=a style='height:50px'></div>" + block("b"), "@page{size:400px;margin:100px;@top-left{width:200px;content:element(h)}}#a{position:running(h)}");
  GLAY_StyledTree bare = *p.t(); // (with the callback the units of another viewport make the boxes again)
  bare.viewport = nullptr;
  p.tree = &bare;
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(placed(p, all), "a 1:100,25+200x50 | b 1:100,100+200x20");
  GLAY_Environment env = viewport(400, 400);
  GLAY_LayoutResult * r = nullptr;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &r, nullptr), GLAY_OK);
  EXPECT_EQ(glay_fragment_child_count(glay_fragment_child(glay_fragment_child(glay_layout_result_fragment(r), 0), 0)), 2u);
  glay_layout_result_unref(r);
  Printed again = print(cx.c);
  EXPECT_EQ(placed(p, again), "a 1:100,25+200x50 | b 1:100,100+200x20");
}

// CSS Generated Content 3, "Cross references": what is where the link leads, as the boxes and the pages have it in the end; no browser has any of it.
TEST(Page, CrossReferences) {
  struct Case {
    const char * sheet, * body, * want;
    int passes;
  };
  const char * const book = "<a href='#c1'></a><a href='#c2'></a><h1 id=c1 style='break-before:page'>One</h1><p></p><h1 id=c2 style='break-before:page'>Two</h1>";
  for (const Case & k : std::vector<Case>{
           // The section's two examples: "discussed on page 137", and a table of contents.
           {"a::after{content:target-counter(url('#c1'),page)}a[href='#c2']::after{content:target-counter(attr(href),page)}a{string-set:t content(after)}@page{@top-left{content:string(t) ' ' string(t,last)}}", book, "[2 3] [3 3] [3 3]", 2},
           {"a::after{content:target-counter(attr(href),page,lower-roman) '/' target-counter(attr(href),pages)}a{string-set:t content(after)}@page{@top-left{content:string(t) ' ' string(t,last)}}", book,
               "[ii/3 iii/3] [iii/3 iii/3] [iii/3 iii/3]", 2},
           {"@page{counter-increment:page 10}a::after{content:target-counter('#c2',page)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", book, "[30] [30] [30]", 2},
           // A counter of the document needs no page; nor does a text.
           {"h1{counter-increment:c}a::after{content:target-counter(attr(href),c) target-text(attr(href)) target-text(attr(href),first-letter)}a{string-set:t content(after)}@page{@top-left{content:string(t) ' ' string(t,last)}}", book,
               "[1OneO 2TwoT] [2TwoT 2TwoT] [2TwoT 2TwoT]", 1},
           {"h1{counter-increment:c}h1::before{content:counter(c) '. '}h1::after{content:' (' counter(c) ')'}a::after{content:target-text(attr(href),before) target-text(attr(href),content) target-text(attr(href),after)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}",
               book, "[1.One(1)] [2.Two(2)] [2.Two(2)]", 1},
           {"section{counter-reset:s;counter-increment:s}div{counter-increment:s}div::before{content:target-counters('#x',s,'.') ' ' target-counters('#x',s,'-',upper-roman) ' ' target-counter('#x',s)}div{string-set:t content(before)}@page{@top-left{content:string(t)}}",
               "<div></div><section><section><p id=x></p></section></section>", "[1.1 I-I 1]", 1},
           // "If there's no fragment, if the ID referenced isn't there, or if the URL points to an outside document, the user agent must treat that as an error."
           {"a::after{content:'<' target-counter(attr(href),page) target-text(attr(href)) target-counters(attr(href),page,'.') '>'}a{string-set:t content(after)}@page{@top-left{content:string(t) string(t,last)}}",
               "<a href='#none'></a><a href='http://example.com/#x'></a><p id=x></p>", "[<><>]", 1},
           // From a margin box, and from what is in one.
           {"@page{@top-left{content:'of ' target-counter('#c2',page)}}", book, "[of 3] [of 3] [of 3]", 3},
           {"i{display:none}@page{@top-left{content:target-counter('#i',page) target-text('#i')}}", "<p></p><i>x</i><p style='break-before:page'></p><i id=i>y</i>", "[2y] [2y]", 3},
           {"h1{position:running(h)}h1::after{content:' to ' target-counter('#x',page)}@page{@top-left{content:element(h)}}", "<h1>A</h1><p></p><p id=x style='break-before:page'></p>", "[A to 2] [A to 2]", 2},
           // Targets with no box, or an empty one, or in a running element: where they would be.
           {"a::after{content:target-counter('#x',page)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p></p><p style='break-before:page'></p><i id=x style='display:none'></i>", "[2] [2]", 2},
           {"a::after{content:target-counter('#x',page)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p></p><p style='break-before:page'><i id=x></i>X</p>", "[2] [2]", 2},
           {"a::after{content:target-counter('#x',page)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p></p><div id=x style='display:contents'><p style='break-before:page'>X</p></div>", "[2] [2]", 2},
           {"a::after{content:target-counter('#x',page)}a{string-set:t content(after)}h1{position:running(h)}@page{@top-left{content:string(t)}}", "<a></a><p></p><p style='break-before:page'></p><h1 id=x></h1>", "[2] [2]", 2},
           {"a::after{content:target-counter('#x',page)}a{string-set:t content(after)}@page{@top-left{content:string(t,last)}}", "<p></p><p style='break-before:page'></p><i id=x style='display:none'></i><a></a>", "[] [2]", 2},
           // The text of one goes into another's, whichever is first.
           {"p::before{content:'x' target-text(attr(title),before)}p{string-set:t content(before)}@page{@top-left{content:string(t)}}", "<p title='#b'></p><p id=b title='#c'></p><p id=c title='#d'></p>", "[xxx]", 1},
           // One that leads round to where it is shows nothing there, and the rest of each text stands, whoever asks for it.
           {"p::before{content:'x' target-text(attr(title),before)}p{string-set:t content(before)}@page{@top-left{content:string(t) ' ' string(t,last)}}", "<p id=a title='#a'></p>", "[x x]", 1},
           {"p::before{content:attr(id) target-text(attr(title),before)}p{string-set:t content(before)}@page{@top-left{content:string(t) ' ' string(t,last)}}",
               "<p id=o title='#a'></p><p id=a title='#b'></p><p id=b title='#c'></p><p id=c title='#a'></p><p id=d title='#e'></p><p id=e title='#d'></p><p id=f title='#e'></p>", "[oa fe]", 1},
           {"p::before{content:attr(id) target-text(attr(title),after)}p::after{content:'z' target-text(attr(title),before)}p{string-set:t content(before) '|' content(after)}@page{@top-left{content:string(t) ' ' string(t,last)}}",
               "<p id=a title='#b'></p><p id=b title='#b'></p>", "[az|zb b|z]", 1},
           // The text of a pseudo-element of an element with no box where it is, the document's all the same.
           {"h1{position:running(h);counter-increment:c}h1::before{content:counter(c) '. ' open-quote}h1::after{content:close-quote ' end'}a::after{content:target-text('#x',before) target-text('#x',content) target-text('#x',after)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}",
               "<a></a><h1>A</h1><h1 id=x>B</h1>", "[2. \u201cB\u201d end]", 1},
           {"div{display:contents;counter-increment:c}p{counter-increment:c}div::before{content:'b' counter(c)}div::after{content:'e'}a::after{content:target-text('#x',before) target-text('#x',after)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}",
               "<a></a><p></p><div id=x>X</div>", "[b1e]", 1},
           {"p::before{display:contents;content:'a' leader('.') 'b'}a::after{content:target-text('#x',before)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p id=x>X</p>", "[ab]", 1},
           {"p::before{content:'a' leader('.') 'b'}a::after{content:target-text('#x',before)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p id=x>X</p>", "[ab]", 1},
           {"p::before{position:absolute;content:'a'}a::after{content:target-text('#x',before)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p id=x>X</p>", "[a]", 1},
           {"i{float:footnote}i::before{content:'n' counter(footnote)}a::after{content:target-text('#x',before)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p>X<i>m</i><i id=x>n</i></p>", "[n2]", 1},
           {"p{display:none}p::before{content:'a'}a::after{content:'<' target-text('#x',before) '>'}a{string-set:t content(after)}@page{@top-left{content:string(t)}}", "<a></a><p id=x>X</p>", "[<>]", 1},
           // The number makes the contents longer, which moves the chapter on: "X" while it is not known, three lines after.
           {"@counter-style s{system:symbols;symbols:'X X X' 'X X X' 'X';suffix:''}@page{size:300px;margin:50px;@top-left{content:string(t)}}body{font:100px/100px Ahem;orphans:1;widows:1;margin:0}a{display:block;width:100px}a::after{content:target-counter('#x',page,s)}h1{margin:0;font:inherit;string-set:t counter(page)}",
               "<a></a><h1 id=x>X</h1>", "[] [2]", 3},
       }) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(words(all), k.want) << k.sheet << k.body;
    EXPECT_TRUE(glay_context_pages_settled(cx.c)) << k.sheet;
    EXPECT_EQ(all.passes, k.passes) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(words(again), k.want) << k.sheet << k.body;
    for (const GLAY_Page & page : again.pages) {
      EXPECT_TRUE(page.stands || strstr(k.sheet, "footnote")) << k.sheet << k.body; // (one with footnotes is laid out again)
    }
  }
}

// A document can be written that never settles: the number that puts the target on page 2 is three lines long, and that which puts it on page 1 is one.
TEST(Page, ACrossReferenceMayNeverSettle) {
  Page p("<a></a><h1 id=x>X</h1>", "@counter-style s{system:symbols;symbols:'X X X' 'X';suffix:''}@page{size:300px;margin:50px}body{font:100px/100px Ahem;orphans:1;widows:1;margin:0}a{display:block;width:100px}a::after{content:target-counter('#x',page,s)}h1{margin:0;font:inherit}");
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(all.passes, 8);
  EXPECT_FALSE(glay_context_pages_settled(cx.c));
}

// What a link leads to is found again after a change.
TEST(Page, ACrossReferenceFollowsAChange) {
  Page p("<a href='#x'></a><p id=x>One</p><p id=y style='break-before:page'>Two</p>",
      "a::after{content:target-text(attr(href)) ' ' target-counter(attr(href),page)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}");
  GLAY_StyledTree bare = *p.t();
  bare.viewport = nullptr;
  p.tree = &bare;
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(words(all), "[One 1] [One 1]");
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("a"), nullptr, nullptr, "href", "#y", 2), GMARK_TREE_OK);
  p.sync();
  GLAY_Change change = {p.el("a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  Printed again = print(cx.c, 400, 400, 40, &all);
  EXPECT_EQ(words(again), "[Two 2] [Two 2]");
  // The ids change places.
  auto * const x = p.el("#x"), * const y = p.el("#y");
  ASSERT_EQ(gmark_tree_element_set_attribute(x, nullptr, nullptr, "id", "y", 1), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_element_set_attribute(y, nullptr, nullptr, "id", "x", 1), GMARK_TREE_OK);
  p.sync();
  change.node = x;
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  EXPECT_EQ(words(print(cx.c)), "[One 1] [One 1]");
  // In a layout that is not in pages there is no page, and the counter is 0; then the pages have it again.
  GLAY_Environment env = viewport(400, 400);
  GLAY_LayoutResult * r = nullptr;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &r, nullptr), GLAY_OK);
  EXPECT_EQ(text_in(glay_fragment_box(glay_layout_result_fragment(r))), "One 0OneTwo");
  glay_layout_result_unref(r);
  EXPECT_EQ(words(print(cx.c)), "[One 1] [One 1]");
}

// What the notes of each page say, each page's in brackets: the text of the boxes that are in its footnote area.
std::string notes(const Printed & all) {
  std::string out;
  for (const GLAY_Page & p : all.pages) {
    const GLAY_Fragment * page = glay_layout_result_fragment(p.result);
    out += out.empty() ? "[" : " [";
    for (size_t i = 0; i < glay_fragment_child_count(page); i++) {
      const GLAY_Fragment * area = glay_fragment_child(page, i);
      if (glay_fragment_box(area) && glay_box_pseudo(glay_fragment_box(area)) == GLAY_PSEUDO_PAGE_FOOTNOTES) {
        for (size_t k = 0; k < glay_fragment_child_count(area); k++) {
          out += (k ? "+" : "") + text_in(glay_fragment_box(glay_fragment_child(area, k)));
        }
      }
    }
    out += "]";
  }
  return out;
}

// CSS Generated Content for Paged Media 3, "Footnotes"; no browser has any of it. Pages of ten lines of ten letters.
const char * const kNotes = "@page{size:100px;margin:0}html,body,p{margin:0}html{font:10px/10px Ahem;orphans:1;widows:1}i{float:footnote}";

// "The bottom margin edge of the footnote area is positioned so that it touches the bottom of the page area", and "Footnote elements from a given page are placed in the
// footnote area of that page in document order".
TEST(Page, FootnotesAreAtTheFootOfThePageOfTheirCalls) {
  struct Case {
    const char * sheet, * body, * at, * text;
  };
  const char * const one = "<p id=a>X<i id=f>n</i></p>";
  for (const Case & k : std::vector<Case>{
           {"", one, "a 1:0,0+100x10 | f 1:0,90+100x10", "[1. n]"},
           {"", "<p id=a>X<i id=f>n</i></p><p id=b>X<i id=g>o</i><i id=h>p</i></p>", "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:0,70+100x10 | g 1:0,80+100x10 | h 1:0,90+100x10", "[1. n2. o3. p]"},
           {"@page{margin:10px;@footnote{border-top:2px solid;margin:5px 7px 3px 1px;padding:4px 0 0 2px}}", one, "a 1:10,10+80x10 | f 1:13,77+70x10", "[1. n]"},
           {"@page{@footnote{height:30px}}", one, "a 1:0,0+100x10 | f 1:0,70+100x10", "[1. n]"},
           {"@page{@footnote{min-height:30px;width:50px;margin-left:auto}}", one, "a 1:0,0+100x10 | f 1:50,70+50x10", "[1. n]"},
           {"@page{@footnote{margin-left:20%;font-size:20px}}", one, "a 1:0,0+100x10 | f 1:20,90+80x10", "[1. n]"},
           // Of each page its own, wherever the call is: in a cell, in columns, in a float, in what is positioned, in a list, in an inline box.
           {"p+p{break-before:page}", "<p id=a>X<i id=f>n</i></p><p id=b>X<i id=g>o</i></p>", "a 1:0,0+100x10 | b 2:0,0+100x10 | f 1:0,90+100x10 | g 2:0,90+100x10", "[1. n] [2. o]"},
           {"table{border-spacing:0}td{padding:0}", "<table><tr><td>X<i id=f>n</i><td>X<i id=g>o</i></table>", "f 1:0,80+100x10 | g 1:0,90+100x10", "[1. n2. o]"},
           {"section{columns:2;column-gap:0;height:20px}", "<section>X<i id=f>n</i><br>X<br>X<i id=g>o</i></section>", "f 1:0,80+100x10 | g 1:0,90+100x10", "[1. n2. o]"},
           {"b{float:right}u{position:absolute;bottom:0}", "<b>X<i id=f>n</i></b><u>X<i id=g>o</i></u><em>X<i id=h>p</i></em>", "f 1:0,70+100x10 | g 1:0,80+100x10 | h 1:0,90+100x10", "[1. n2. o3. p]"},
           // With no call it is where that would be; and its call may be a block.
           {"i::footnote-call{content:none}p+p{break-before:page}", "<p>X</p><p>X<i id=f>n</i></p>", "f 2:0,90+100x10", "[] [1. n]"},
           {"i::footnote-call{display:block}p+p{break-before:page}", "<p>X</p><p>X<i id=f>n</i></p>", "f 2:0,90+100x10", "[] [1. n]"},
           // One that is in another: its call is in that, and it comes after.
           {"", "<p>X<i id=f>n<i id=g>o</i></i></p>", "f 1:0,80+100x10 | g 1:0,90+100x10", "[1. n22. o]"},
           // Its counters and its strings are those of its place in the document.
           {"i{counter-increment:c}i::before{content:counter(c)}p::before{content:counter(c)}", "<p>X<i id=f>n</i></p><p>X</p>", "f 1:0,90+100x10", "[1. 1n]"},
           {"i::footnote-marker{content:none}", one, "a 1:0,0+100x10 | f 1:0,90+100x10", "[n]"},
           // What is not one: it is where it was, as `float` is of no effect there; and in what is not a page there is none.
           {"div{display:flex}", "<div><i id=f>n</i></div>", "f 1:0,0+10x10", "[]"},
           {"i{position:absolute;top:30px}", "<div><i id=f>n</i></div>", "f 1:0,30+10x10", "[]"},
           {"i{display:none}", one, "a 1:0,0+100x10", "[]"},
       }) {
    Page p(k.body, std::string(kNotes) + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    EXPECT_EQ(notes(all), k.text) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
  }
}

// The area at the other edge of the page (`float: top`), and as wide as what is in it, which its margins place.
TEST(Page, FootnoteAreaMayBeAtTheTopAndAsWideAsItsNotes) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const one = "<p id=a>X<i id=f>n</i></p>";
  const char * const two = "<p id=a>X<i id=f>n</i></p><p id=b>X<i id=g>oo oo</i></p>";
  for (const Case & k : std::vector<Case>{
           {"@page{@footnote{float:top}}", one, "a 1:0,10+100x10 | f 1:0,0+100x10"},
           {"@page{@footnote{float:block-start;margin-bottom:5px}}", one, "a 1:0,15+100x10 | f 1:0,0+100x10"},
           {"@page{margin:10px;@footnote{float:top;margin-top:3px}}", one, "a 1:10,23+80x10 | f 1:10,13+80x10"},
           {"@page{@footnote{width:max-content}}", one, "a 1:0,0+100x10 | f 1:0,90+40x10"},
           {"@page{@footnote{width:max-content;margin-left:auto;margin-right:auto}}", one, "a 1:0,0+100x10 | f 1:30,90+40x10"},
           {"@page{@footnote{width:fit-content;margin-left:auto}}", two, "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:20,80+80x10 | g 1:20,90+80x10"},
           {"@page{@footnote{width:min-content}}", two, "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:0,50+20x20 | g 1:0,70+20x30"},
           {"@page{@footnote{width:max-content;max-width:30px}}", one, "a 1:0,0+100x10 | f 1:0,80+30x20"},
           {"@page{@footnote{max-width:max-content;min-width:60px}}", one, "a 1:0,0+100x10 | f 1:0,90+60x10"},
           // With a float at the top of the page too: the area is at its edge, and the float under it.
           {"@page{@footnote{float:top}}b{float:top;float-reference:page;display:block}", "<b>f</b><p id=a>X<i id=f>n</i></p>", "a 1:0,20+100x10 | f 1:0,0+100x10"},
       }) {
    Page p(k.body, std::string(kNotes) + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet;
  }
}

// "footnote-display": one under the other, one after the other, or so where two have room on a line.
TEST(Page, FootnotesMayShareALine) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const three = "<p>X<i>n<b id=a></b></i><i>o<b id=b></b></i><i>pppp<b id=c></b></i></p>";
  for (const Case & k : std::vector<Case>{
           {"", three, "a 1:40,70+5x5 | b 1:40,80+5x5 | c 1:70,90+5x5"},
           {"i{footnote-display:inline}", three, "a 1:40,80+5x5 | b 1:95,80+5x5 | c 1:70,90+5x5"},
           {"@page{size:120px 100px}i{footnote-display:compact}", three, "a 1:40,80+5x5 | b 1:95,80+5x5 | c 1:70,90+5x5"},
           {"@page{size:99px 100px}i{footnote-display:compact}", three, "a 1:40,70+5x5 | b 1:40,80+5x5 | c 1:70,90+5x5"},
           {"@page{size:120px 100px}i{footnote-display:compact}", "<p>X<i>n<b id=a></b></i><i>o<b id=b></b><u style='display:block'>x</u></i></p>", "a 1:40,70+5x5 | b 1:40,80+5x5"},
       }) {
    Page p(k.body, std::string(kNotes) + "b{display:inline-block;width:5px;height:5px;vertical-align:top}" + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
  }
}

// `float-reference: column` puts a footnote at the foot of the column its call is in: the column is that much shorter, and a line goes to the next one with its
// footnote where that has no room. No browser has footnotes; each place is worked out by hand. `b` marks a line.
TEST(Page, FootnotesAtTheFootOfAColumn) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const sheet = "section{columns:2;column-gap:0;column-fill:auto;height:60px}i{float-reference:column}b{display:inline-block;width:5px;height:5px;vertical-align:top}";
  for (const Case & k : std::vector<Case>{
           {"", "<section>X<i id=f>n</i></section>", "f 1:0,50+50x10"},
           // Each column's own.
           {"", "<section>X<i id=f>n</i><br>2<br>3<br>4<br>5<br><b id=a></b><br>X<i id=g>o</i></section>", "a 1:50,0+5x5 | f 1:0,50+50x10 | g 1:50,50+50x10"},
           // The sixth line has no room with its footnote under it.
           {"", "<section>1<br>2<br>3<br>4<br>5<br>X<i id=f>n</i><b id=a></b></section>", "a 1:68.20312,0+5x5 | f 1:50,50+50x10"},
           // Nor has the fifth, with a footnote of two lines; the area's border takes room too.
           {"", "<section>1<br>2<br>3<br>4<br>X<i id=f>aaaa</i><b id=a></b></section>", "a 1:68.20312,0+5x5 | f 1:50,40+50x20"},
           {"@page{@footnote{border-top:2px solid}}", "<section>1<br>2<br>3<br>4<br>5<b id=a></b>X<i id=f>n</i></section>", "a 1:60,0+5x5 | f 1:50,50+50x10"},
           // One that takes no height needs no room under a full column.
           {"i::footnote-marker{content:none}", "<section>1<br>2<br>3<br>4<br>5<br>X<i id=f></i></section>", "f 1:0,60+50x0"},
           // Balanced columns are as high as the text and the footnotes need.
           {"section{column-fill:balance;height:auto}", "<section>X<i id=f>n</i><br>2<br>3<br><b id=a></b></section><p><b id=c></b></p>", "a 1:50,10+5x5 | c 1:0,30+5x5 | f 1:0,20+50x10"},
           // The area at the top of the column, and the text under it.
           {"@page{@footnote{float:top}}", "<section><b id=a></b>X<i id=f>n</i></section>", "a 1:0,10+5x5 | f 1:0,0+50x10"},
           // In no column it is at the foot of the page, and beside one that is in a column.
           {"", "<p>X<i id=f>n</i></p><section>X<i id=g>o</i></section>", "f 1:0,90+100x10 | g 1:0,60+50x10"},
           // In what spans the columns it is the page's.
           {"h2{column-span:all;margin:0;font:inherit}", "<section><h2>X<i id=f>n</i></h2>X<i id=g>o</i></section>", "f 1:0,90+100x10 | g 1:0,50+50x10"},
           // One that is in another is in the same column.
           {"", "<section>X<i id=f>n<i id=g>o</i></i></section>", "f 1:0,40+50x10 | g 1:0,50+50x10"},
           // With no call box it is in the column, and on the line, where its call would be.
           {"i::footnote-call{content:none}", "<section>X<i id=f>n</i></section>", "f 1:0,50+50x10"},
           {"i::footnote-call{content:none}", "<section>X<i id=f>n</i><br>2<br>3<br>4<br>5<br><b id=a></b><br>X<i id=g>o</i></section>", "a 1:50,0+5x5 | f 1:0,50+50x10 | g 1:50,50+50x10"},
           {"i::footnote-call{content:none}", "<section>1<br>2<br>3<br>4<br>5<br>X<i id=f>n</i><b id=a></b></section>", "a 1:60,0+5x5 | f 1:50,50+50x10"},
           {"i::footnote-call{content:none}", "<section><i id=f>n</i>X<br>2<br>3<br>4<br>5<br>6<br><i id=g>o</i><b id=a></b></section>", "a 1:50,10+5x5 | f 1:0,50+50x10 | g 1:50,50+50x10"},
           // Columns that go on over the pages have theirs on each.
           {"section{height:140px}", "<section>X<i id=f>n</i><br><div style='height:90px'></div><div style='height:100px'></div>X<i id=g>o</i></section>",
               "f 1:0,90+50x10 | g 2:0,30+50x10"},
       }) {
    Page p(k.body, std::string(kNotes) + sheet + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
  }
}

// A footnote that no column has room for under its call's line is divided: it goes on at the foot of the next column, in a column that holds footnotes
// alone where the text has ended, and from the last column at the foot of the next page. Worked by hand: ten letters a page line, five a column line, 10px
// lines; a footnote is its number, a period, a space and its words.
TEST(Page, AFootnoteNoColumnCanHoldIsDivided) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const sheet = "section{columns:2;column-gap:0;column-fill:auto;height:20px}i{float-reference:column;orphans:1;widows:1}"
      "b{display:inline-block;width:5px;height:5px;vertical-align:top}";
  for (const Case & k : std::vector<Case>{
           // "1. aaaa bbbb cccc" is three lines of a column: one under X, two in the column beside it, which holds nothing else.
           {"", "<section>X<i id=f>aaaa bbbb cccc</i></section>", "f 1:0,10+50x10 1:50,0+50x20 2:0,90+100x10"},
           // Five lines: the two that neither column holds are at the foot of the next page.
           {"", "<section>X<i id=f>aaaa bbbb cccc dddd eeee</i></section>", "f 1:0,10+50x10 1:50,0+50x20 2:0,80+100x20"},
           // Two on a line that has room under it for one.
           {"", "<section>X<i id=f>n</i><i id=g>o</i></section>", "f 1:0,10+50x10 | g 1:50,10+50x10"},
           // The next column has text too: what goes on is at its foot, and the text over it.
           {"section{height:30px}", "<section>X<i id=f>aaaa bbbb</i><br>Y<br><b id=a></b></section>", "a 1:50,10+5x5 | f 1:0,10+50x20 1:50,20+50x10"},
           // What goes on has its room first, and the text gives way, as a page's does: the last line of this column is in the one past the used count.
           {"", "<section>X<i id=f>aaaa</i><br>Y<br><b id=a></b></section>", "a 1:100,0+5x5 | f 1:0,10+50x10 1:50,10+50x10"},
           // Where what no break divides fills the column, what goes on passes it by.
           {"#a{height:20px}", "<section>X<i id=f>aaaa</i><br><b id=a></b></section>", "a 1:50,0+5x20 | f 1:0,10+50x10 2:0,90+100x10"},
           // What nothing divides and no column is high enough for is the next page's.
           {"i b{height:40px}", "<section>X<i id=f><b></b></i></section>", "f 2:0,60+100x40"},
           // Nor has a column of one line room for any of it under that line.
           {"section{height:10px}", "<section>X<i id=f>n</i></section>", "f 1:50,0+50x10"},
           // Three columns.
           {"section{columns:3}@page{size:150px 100px}", "<section>X<i id=f>aaaa bbbb cccc</i></section>", "f 1:0,10+50x10 1:50,0+50x20 1:100,10+50x10"},
       }) {
    Page p(k.body, std::string(kNotes) + sheet + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
  }
}

// Footnotes of many lengths in columns of many heights: the columns settle, and every footnote is shown once.
TEST(Page, EveryFootnoteOfTheColumnsIsShownOnce) {
  uint32_t seed = 7;
  const auto draw = [&seed](uint32_t below) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 16) % below;
  };
  for (int round = 0; round < 40; round++) {
    const uint32_t n = 1 + draw(10), height = 120 + 10 * draw(8);
    std::string body = "<section><p>x";
    for (uint32_t i = 0; i < n; i++) {
      for (uint32_t k = 1 + draw(3); k; k--) { /* (two footnotes on one line may have no room in any column) */
        body += "<br>x";
      }
      body += "<i>";
      for (uint32_t k = 0, words = 1 + draw(4); k < words; k++) {
        body += k ? " nnn" : "nnn";
      }
      body += draw(4) ? "</i>" : "</i></p><p>y";
    }
    body += "</p></section>";
    const std::string sheet = std::string("section{columns:2;column-gap:0;") + (draw(2) ? "column-fill:auto;height:" + std::to_string(height) + "px" : "") +
        "}i{float-reference:column}@page{size:100px 200px}p{orphans:" + std::to_string(1 + draw(2)) + "}";

    Page p(body, std::string(kNotes) + sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.error, "") << round << sheet << body;
    size_t shown = 0;
    for (const GLAY_Page & page : all.pages) {
      std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(page.result)};
      while (!todo.empty()) {
        const GLAY_Fragment * f = todo.back();
        todo.pop_back();
        const GLAY_Box * box = glay_fragment_box(f);
        shown += box && glay_box_pseudo(box) == GLAY_PSEUDO_PAGE_FOOTNOTES ? glay_fragment_child_count(glay_fragment_child(f, 0)) : 0; /* (none is divided here) */
        for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
          todo.push_back(glay_fragment_child(f, i));
        }
      }
    }
    EXPECT_EQ(shown, n) << round << " " << sheet << body;
  }
}

// The same in columns too low for them, where lines share footnotes and footnotes are divided: the pages end, and no footnote is lost.
TEST(Page, DividedFootnotesAreAllShown) {
  uint32_t seed = 11;
  const auto draw = [&seed](uint32_t below) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 16) % below;
  };
  for (int round = 0; round < 60; round++) {
    const uint32_t n = 1 + draw(8), height = 10 + 10 * draw(5), columns = 2 + draw(2);
    std::string body = "<section><p>x";
    for (uint32_t i = 0; i < n; i++) {
      for (uint32_t k = draw(3); k; k--) {
        body += "<br>x";
      }
      body += "<i>";
      for (uint32_t k = 0, words = 1 + draw(6); k < words; k++) {
        body += k ? " nnn" : "nnn";
      }
      body += draw(5) ? "</i>" : "</i></p><p>y";
    }
    body += "</p></section>";
    const std::string sheet = "section{columns:" + std::to_string(columns) + ";column-gap:0;" +
        (draw(2) ? "column-fill:auto;height:" : "height:") + std::to_string(height) + "px}i{float-reference:column}@page{size:100px 100px}";
    Page p(body, std::string(kNotes) + sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    ASSERT_EQ(all.error, "") << round << " " << sheet << body;
    std::set<GLAY_Node> shown;
    for (const GLAY_Page & page : all.pages) {
      std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(page.result)};
      while (!todo.empty()) {
        const GLAY_Fragment * f = todo.back();
        todo.pop_back();
        const GLAY_Box * box = glay_fragment_box(f);
        if (box && glay_box_pseudo(box) == GLAY_PSEUDO_PAGE_FOOTNOTES) {
          for (size_t part = 0; part < glay_fragment_child_count(f); part++) { /* (what went on, and the column's own) */
            const GLAY_Fragment * in = glay_fragment_child(f, part);
            for (size_t i = 0; i < glay_fragment_child_count(in); i++) {
              shown.insert(glay_box_node(glay_fragment_box(glay_fragment_child(in, i))));
            }
          }
        }
        for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
          todo.push_back(glay_fragment_child(f, i));
        }
      }
    }
    EXPECT_EQ(shown.size(), n) << round << " " << sheet << body;
  }
}

// The footnotes of a column are drawn in their area, over the pages.
TEST(Page, AColumnsFootnotesArePainted) {
  Page p("<section>X<i id=f>n</i><br><div style='height:90px'></div><div style='height:100px'></div>X<i id=g>o</i></section>",
      std::string(kNotes) + "section{columns:2;column-gap:0;column-fill:auto;height:140px}i{float-reference:column;background:red}", false, true);
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.error, "");
  EXPECT_EQ(painted(p, cx, all), "2 | f 1:0,90+50x10 | g 2:0,30+50x10");
}

// How the page is shared: a footnote "must never be placed on a page before the footnote reference", and `footnote-policy` says what gives where it has no room on that page.
TEST(Page, FootnotesAndTheTextShareThePage) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const last = "<div style='height:80px'></div><p id=a>X<i id=f></i></p>", * const two = "<div style='height:70px'></div><p id=a>X<br>X<i id=f></i></p>";
  for (const Case & k : std::vector<Case>{
           // It fits under its call, and takes the room of what comes after that.
           {"i{height:20px}", "<div style='height:70px'></div><p id=a>X<i id=f></i></p><p id=b>X</p>", "a 1:0,70+100x10 | b 2:0,0+100x10 | f 1:0,80+100x20"},
           // It does not: it goes on at the next page, or its line does, or its paragraph.
           {"i{height:20px}", last, "a 1:0,80+100x10 | f 1:0,90+100x10 2:0,90+100x10"},
           {"i{height:20px;footnote-policy:line}", last, "a 2:0,0+100x10 | f 2:0,80+100x20"},
           {"i{height:20px;footnote-policy:line}", two, "a 1:0,70+100x19.98438 2:0,0+100x10 | f 2:0,80+100x20"},
           {"i{height:20px;footnote-policy:block}", two, "a 2:0,0+100x20 | f 2:0,80+100x20"},
           {"p{orphans:2}i{height:20px;footnote-policy:line}", two, "a 2:0,0+100x20 | f 2:0,80+100x20"},
           // One that takes no height needs no room: it is on the page of its call, at the foot, or under the area's border.
           {"", "<div style='height:80px'></div><p>XXXXXXXXXX <i id=f></i></p>", "f 1:0,100+100x0"},
           {"", "<p><i id=f></i></p>", "f 1:0,100+100x0"},
           {"@page{@footnote{border-top:2px solid}}", "<div style='height:80px'></div><p>X<i id=f></i></p>", "f 1:0,100+100x0"},
           // What cannot be divided goes with its line.
           {"i{height:20px;break-inside:avoid}", last, "a 2:0,0+100x10 | f 2:0,80+100x20"},
           // (But on the first line of a page it is the footnote that goes, to be divided where there is no other way.)
           {"i{height:95px;break-inside:avoid}", "<p id=a>X<i id=f></i></p><p id=b style='height:85px'></p>", "a 1:0,0+100x10 | b 1:0,10+100x85 | f 2:0,5+100x95"},
           // Where the page has a rest of the last one and text: the rest is first, and what follows it waits while it is not at its end.
           {"@page{@footnote{max-height:20px}}i{height:50px}", "<p id=a>X<i id=f></i></p><p style='break-before:page'>X</p><p id=b>X<i id=g></i></p><p id=c style='break-before:page'>X</p>",
               "a 1:0,0+100x10 | b 2:0,10+100x10 | c 3:0,0+100x10 | f 1:0,80+100x20 2:0,80+100x20 3:0,80+100x10 | g 3:0,90+100x10 4:0,60+100x40"},
           // And where the text has no room beside it, it has the page to itself.
           {"i{height:150px}", "<p id=a>X<i id=f></i></p><p id=b style='break-before:page;contain:size;height:40px'></p>", "a 1:0,0+100x10 | b 3:0,0+100x40 | f 1:0,20+100x80 2:0,30+100x70"},
           // A row under a repeated header is the first of its page.
           {"table{border-spacing:0}td{padding:0}i{height:95px;footnote-policy:line}",
               "<table><thead><tr><td>X</thead><tr><td>X</td></tr><tr style='break-before:page'><td>X<i id=f></i></table>", "f 2:0,20+100x80 3:0,85+100x15"},
           // One in another is on the page of that, though what comes after the call is on the next.
           {"i{height:10px}b{display:inline-block;width:95px;height:10px;vertical-align:top}", "<div style='height:70px'></div><p id=a>X<i id=f><i id=g></i></i><b></b></p>", "a 1:0,70+100x10 2:0,0+100x10 | f 1:0,80+100x10 | g 1:0,90+100x10"},
           // Of a line more there is no room; the area is as high as the lines that are there.
           {"i{line-height:20px}b{display:inline-block;width:5px;height:5px;vertical-align:top}", "<div style='height:30px'></div><p id=a>X<i>x<br>y<b id=f></b><br>z</i></p>", "a 1:0,30+100x20 | f 1:10,80+5x5"},
           // What is positioned does not go with a break: its footnote has the room there is.
           {"u{position:absolute;bottom:0}i{height:20px}", "<p id=a>X<i id=f></i></p><u id=b>X<i id=g></i></u>", "a 1:0,0+100x10 | b 1:0,50+18.20312x10 | f 1:0,60+100x20 | g 1:0,80+100x20"},
           // The area is no more than 80% of the page unless @footnote says so, but where there is nothing else on it.
           {"i{height:150px}", "<p id=a>X<i id=f></i></p><p id=b>X</p>", "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:0,20+100x80 2:0,30+100x70"},
           {"@page{@footnote{max-height:30px}}i{height:50px}", "<p id=a>X<i id=f></i></p><p id=b>X</p>", "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:0,70+100x30 2:0,80+100x20"},
           {"@page{@footnote{max-height:none}}i{height:95px}", "<p id=a>X<i id=f></i></p>", "a 1:0,0+100x10 | f 1:0,10+100x90 2:0,95+100x5"},
           // Two on a line and more than there is room for: what does not begin waits for the one before it.
           {"i{height:60px}", "<p id=a>X<i id=f></i></p><p id=b>X<i id=g></i></p><p id=c>X</p>", "a 1:0,0+100x10 | b 1:0,10+100x10 | c 2:0,0+100x10 | f 1:0,20+100x60 | g 1:0,80+100x20 2:0,60+100x40"},
           // A paragraph that is the first of the page stays, though its footnote is not to be divided.
           {"i{height:95px;footnote-policy:block}", "<p id=a>X<i id=f></i></p><p id=b>X</p>", "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:0,20+100x80 2:0,85+100x15"},
       }) {
    Page p(k.body, std::string(kNotes) + "i{display:block}i::footnote-marker{content:none}" + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    EXPECT_TRUE(glay_context_pages_settled(cx.c)) << k.sheet << k.body;
    const std::string said = notes(all); // (their boxes are good until the page is laid out again)
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
    EXPECT_EQ(notes(again), said) << k.sheet << k.body;
  }
}

// "The footnote counter may be reset on each page": the value "should depend on the position of the footnote element in the document tree", so it runs on over what a page does not reset.
TEST(Page, TheFootnoteCounterMayBeginAgainOnAPage) {
  struct Case {
    const char * sheet, * want;
  };
  const char * const body = "<p>X<i>a</i><i>b</i></p><p>X<i>c</i></p><p>X</p><p>X<i>d</i><i>e</i></p>";
  for (const Case & k : std::vector<Case>{
           {"", "[1. a2. b] [3. c] [] [4. d5. e]"},
           {"@page{counter-reset:footnote}", "[1. a2. b] [1. c] [] [1. d2. e]"},
           {"@page{counter-reset:footnote 4}", "[5. a6. b] [5. c] [] [5. d6. e]"},
           {"@page:right{counter-reset:footnote}", "[1. a2. b] [3. c] [] [1. d2. e]"},
           {"@page:first{counter-reset:other}@page:left{counter-set:footnote 9}", "[1. a2. b] [10. c] [] [10. d11. e]"},
           {"i{counter-increment:footnote 2}", "[2. a4. b] [6. c] [] [8. d10. e]"},
           {"i{counter-increment:none}", "[1. a2. b] [3. c] [] [4. d5. e]"},
           {"html{counter-reset:footnote 10}", "[11. a12. b] [13. c] [] [14. d15. e]"},
           {"i::footnote-marker{content:counter(footnote,lower-roman) counter(page) '/' counter(pages)}", "[i1/4aii1/4b] [iii2/4c] [] [iv4/4dv4/4e]"},
           {"p:first-child i:first-child::footnote-marker{content:counter(pages)}", "[4a2. b] [3. c] [] [4. d5. e]"},
       }) {
    Page p(body, std::string(kNotes) + "p+p{break-before:page}" + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(notes(all), k.want) << k.sheet;
    if (!*k.sheet) {
      EXPECT_EQ(all.passes, 1); // nothing asked for the number of pages
    }
    EXPECT_TRUE(glay_context_pages_settled(cx.c)) << k.sheet;
    // The call has the same number as its note.
    EXPECT_NE(text_in(glay_fragment_box(glay_fragment_child(glay_layout_result_fragment(all.pages[0].result), 0))), "") << k.sheet;
  }
}

// The box of a call may have others in it, as that of an image.
TEST(Page, AFootnotesCallMayBeAnImage) {
  Page p("<div style='height:80px'></div><p id=a>X<i id=f></i></p>",
      std::string(kNotes) + "i{display:block;height:20px}i::footnote-marker{content:none}i::footnote-call{content:url(x.png) url(y.png)}", false, true);
  GLAY_StyledTree with = *p.t();
  with.viewport = nullptr;
  with.image = [](void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Value *, bool * valid, GLAY_Replaced * out, GLAY_Error *) {
    out->has_natural_width = out->has_natural_height = true;
    out->natural_width = out->natural_height = U(5);
    *valid = true;
    return GLAY_OK;
  };
  p.tree = &with;
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(placed(p, all), "a 1:0,80+100x10 | f 1:0,90+100x10 2:0,90+100x10");
}

// They have no box in the document, and its pages are laid out again after a change of one.
TEST(Page, FootnotesFollowAChange) {
  Page p("<p id=a>X<i id=f style='height:10px'></i></p><p id=b style='break-before:page'>X</p>", std::string(kNotes) + "i{display:block}i::footnote-marker{content:none}", false, true);
  GLAY_StyledTree bare = *p.t();
  bare.viewport = nullptr;
  p.tree = &bare;
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(placed(p, all), "a 1:0,0+100x10 | b 2:0,0+100x10 | f 1:0,90+100x10");
  const auto change = [&](const char * style) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#f"), nullptr, nullptr, "style", style, strlen(style)), GMARK_TREE_OK);
    p.sync();
    GLAY_Change one = {p.el("#f"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &one, 1, nullptr), GLAY_OK);
  };
  change("height:120px");
  Printed more = print(cx.c, 400, 400, 40, &all);
  EXPECT_EQ(placed(p, more), "a 1:0,0+100x10 | b 2:0,0+100x10 | f 1:0,20+100x80 2:0,60+100x40");
  change("height:110px");
  Printed less = print(cx.c, 400, 400, 40, &more);
  EXPECT_EQ(placed(p, less), "a 1:0,0+100x10 | b 2:0,0+100x10 | f 1:0,20+100x80 2:0,70+100x30");
  change("height:10px");
  EXPECT_EQ(placed(p, print(cx.c, 400, 400, 40, &less)), "a 1:0,0+100x10 | b 2:0,0+100x10 | f 1:0,90+100x10");
}

// A page with footnotes is laid out again though nothing on it has changed: what goes on there is of the page before, and its number of pages of those after.
TEST(Page, FootnotesOfAPageThatDidNotChange) {
  // Page 2 has as much of the document at each width, and room for less of its footnote where it is narrow; page 3 has the rest, or none.
  Page p("<p>X</p><p style='break-before:page'>X<i>x x x x x x x x x x x x x x x x x x x x x x x x x x x<b id=a></b></i></p><p style='break-before:page'>X</p>",
      std::string(kNotes) + "@page{size:auto;@footnote{max-height:60px}}b{display:inline-block;width:5px;height:5px;vertical-align:top}", false, true);
  Context cx(p);
  Printed was = print(cx.c, 100, 100);
  EXPECT_EQ(placed(p, was).substr(0, 4), "a 2:");
  for (double width : {60., 100.}) {
    Printed now = print(cx.c, 100, 100, 40, &was, 0, 0, 8, width);
    Context fresh(p);
    EXPECT_EQ(placed(p, now), placed(p, print(fresh.c, 100, 100, 40, nullptr, 0, 0, 8, width))) << width;
    EXPECT_EQ(placed(p, now).substr(0, 4), width < 100 ? "a 3:" : "a 2:");
    EXPECT_TRUE(now.pages.size() == 3 && now.pages[0].stands && !now.pages[2].stands) << width;
    std::swap(was.pages, now.pages);
  }

  Page q("<p>X</p><p style='break-before:page'>X<i>n</i><i>m</i><i>o</i></p><div id=c style='break-before:page;height:20px'></div>", std::string(kNotes) + "i:first-child::footnote-marker{content:counter(pages)}", false, true);
  GLAY_StyledTree bare = *q.t();
  bare.viewport = nullptr;
  q.tree = &bare;
  Context cq(q);
  Printed three = print(cq.c);
  EXPECT_EQ(notes(three), "[] [3n2. m3. o] []");
  const char * const style = "break-before:page;height:120px";
  ASSERT_EQ(gmark_tree_element_set_attribute(q.el("#c"), nullptr, nullptr, "style", style, strlen(style)), GMARK_TREE_OK);
  q.sync();
  GLAY_Change change = {q.el("#c"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cq.c, &change, 1, nullptr), GLAY_OK);
  EXPECT_EQ(notes(print(cq.c, 400, 400, 40, &three)), "[] [4n2. m3. o] [] []");
}

// There may be so many of them, with the running elements.
TEST(Page, WhatIsTakenOutOfTheFlowIsLimited) {
  Page p("<h1>A</h1><p>X<i>a</i><i>b</i></p>", std::string(kNotes) + "h1{position:running(h)}", false, true);
  for (uint64_t most : {3u, 2u}) {
    GLAY_Limits limits{};
    limits.max_moved_boxes = most;
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = p.t();
    o.registry = registry();
    o.fonts = glay_test_fonts(true);
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    EXPECT_EQ(print(c).error.substr(0, 15), most == 3 ? "" : "max_moved_boxes");
    glay_context_destroy(c);
  }
}

// What is not built of them.
// The boxes of footnotes are made for each part of a page's calls that is tried, and dropped; what was kept of them by their address is not that of the boxes made there next. Lines
// with a note each, of which more and more go on: laid out twice by one context and once by another they are the same, and nothing is left behind.
TEST(Page, FootnotesOfManyLines) {
  const auto lay = [](const std::string & body, const std::string & sheet, const std::string & what, size_t least) {
    Page p(body, sheet, false, true);
    Counter counter;
    std::string one, again, other;
    {
      Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &counter.a), fresh(p);
      Printed first = print(cx.c);
      ASSERT_EQ(first.error, "") << what;
      EXPECT_GE(first.pages.size(), least) << what;
      one = notes(first) + placed(p, first);
      Printed second = print(cx.c);
      again = notes(second) + placed(p, second);
      Printed third = print(fresh.c);
      other = notes(third) + placed(p, third);
    }
    EXPECT_EQ(one, again) << what;
    EXPECT_EQ(one, other) << what;
    EXPECT_EQ(counter.live, 0u) << what;
    // Each is shown once, or goes on.
    for (size_t at = 0, n = 1; at != std::string::npos; n++) {
      const std::string name = std::to_string(n) + ". ";
      size_t shown = one.find(name); // (not in "11. ")
      while (shown != std::string::npos && shown && one[shown - 1] >= '0' && one[shown - 1] <= '9') {
        shown = one.find(name, shown + 1);
      }
      at = body.find("<i", at);
      if (at != std::string::npos) {
        at++;
        EXPECT_NE(shown, std::string::npos) << what << " lacks note " << n << ": " << one;
      }
    }
  };
  for (const char * line : {"12px", "16px", "20px"}) {
    for (int n = 1; n <= 14; n++) {
      std::string body = "<p>";
      for (int i = 0; i < n; i++) {
        body += (i ? "<br>line " : "line ") + std::to_string(i) + "<i>u</i>";
      }
      lay(body + "</p>", std::string("@page{size:200px;margin:20px}html{font:12px/20px Ahem}html,body,p{margin:0}i{float:footnote;font-size:10px;line-height:") + line + "}",
          std::to_string(n) + " of " + line, 1);
    }
  }
  // Drawn: up to 12 notes of any length, on pages of any height, in one paragraph or in several.
  uint32_t seed = 20261224;
  const auto draw = [&seed](uint32_t below) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 16) % below;
  };
  for (int round = 0; round < 60; round++) {
    const uint32_t n = draw(13), height = 60 + 10 * draw(15) + draw(10), size = 6 + draw(5);
    std::string body = "<p>x";
    for (uint32_t i = 0; i < n; i++) {
      body += draw(3) ? "<br>line" : "</p><p>part";
      body += "<i>";
      for (uint32_t k = 0, words = 1 + draw(draw(4) ? 4 : 30); k < words; k++) {
        body += (k ? " " : "") + std::string(1 + draw(6), 'n');
      }
      body += "</i>";
    }
    lay(body + "</p>", "@page{size:120px " + std::to_string(height) + "px;margin:10px 0}html{font:10px/12px Ahem;orphans:" + std::to_string(1 + draw(3)) + "}html,body,p{margin:0}i{float:footnote;font-size:" +
            std::to_string(size) + "px;line-height:" + std::to_string(size + draw(6)) + "px}", "round " + std::to_string(round) + " of height " + std::to_string(height) + body, 1);
  }
}

TEST(Page, FootnotesThatAreRefused) {
  for (const char * sheet : {"html{writing-mode:vertical-rl}", "@page{@footnote{float:left}}", "@page{@footnote{position:absolute}}", "@page{@footnote{writing-mode:vertical-rl}}"}) {
    Page p("<p>X<i>a</i></p>", std::string(kNotes) + sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_NE(all.error.find("footnote"), std::string::npos) << sheet << all.error;
  }
}

// So is it where nothing else of the change makes the boxes again: the two that change places are blocks with no text.
TEST(Page, ACrossReferenceFollowsAChangeOfItsTargetAlone) {
  Page p("<a href='#x'></a><section id=x></section><section id=y style='break-before:page'></section>",
      "section{height:20px}a::after{content:target-counter(attr(href),page)}a{string-set:t content(after)}@page{@top-left{content:string(t)}}");
  GLAY_StyledTree bare = *p.t();
  bare.viewport = nullptr;
  p.tree = &bare;
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(words(all), "[1] [1]");
  auto * const x = p.el("#x"), * const y = p.el("#y");
  ASSERT_EQ(gmark_tree_element_set_attribute(x, nullptr, nullptr, "id", "y", 1), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_element_set_attribute(y, nullptr, nullptr, "id", "x", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change changes[] = {{x, GLAY_CHANGE_STYLE}, {y, GLAY_CHANGE_STYLE}};
  ASSERT_EQ(glay_context_changed(cx.c, changes, 2, nullptr), GLAY_OK);
  EXPECT_EQ(words(print(cx.c)), "[2] [2]");
}

TEST(Page, WhatIsNotBuiltIsRefused) {
  struct Case {
    const char * body, * sheet, * want;
  };
  for (const Case & k : {Case{"<div style='height:320px'></div><div class=c><div class=q></div></div>",
               "@page{size:400px;margin:0}@page :first{margin-right:100px}.c{container-type:inline-size}.q{height:100px;break-inside:avoid;contain:size}@container (width>350px){.q{height:50px}}",
               "a query that moves its container to a page that answers it otherwise (a layout cycle)"},
           // The same between pages 2 and 3.
           Case{"<div style='height:720px'></div><div class=c><div class=q></div></div>",
               "@page{size:400px;margin:0}@page :left{margin-right:100px}.c{container-type:inline-size}.q{height:100px;break-inside:avoid;contain:size}@container (width>350px){.q{height:50px}}",
               "a query that moves its container to a page that answers it otherwise (a layout cycle)"},
           Case{"<details open>X</details>", "details::details-content{position:running(h)}", "position"},
           Case{"<div></div>", "div{copy-into:h element}", "copy-into"},
           Case{"<div></div>", "div::before{content:'x';copy-into:h element}", "copy-into"},
           Case{"<div style='flow-into:x'>X</div><div style='flow-from:x'></div>", "", "regions in pages"}}) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error.substr(0, all.error.find(':')), k.want) << k.body << k.sheet;
  }
  // A margin box without content is none.
  Page p(block("i"), "@page{@top-left{color:red}@top-center{content:none}@left-top{content:normal}}@page :left{@top-right{content:'x'}}");
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(all.pages.size(), 1u);
}

// string() in the content of the document (CSS Generated Content for Paged Media 3, 1.1.2): what the name is on the page that the pseudo-element begins on.
TEST(Page, AStringInTheDocument) {
  struct Case {
    const char * sheet, * body, * want;
    int passes;
  };
  const char * const two = "<h1>A</h1><p>x</p><h1>B</h1><p style='break-before:page'>x</p><h1>C</h1>";
  for (const Case & k : std::vector<Case>{
           {"h1{string-set:t content()}p::before{content:string(t) string(t,last) string(t,start) string(t,first-except) '.'}", two, "AABA.xBCCB.xC", 2},
           {"h1{string-set:t content()}p::after{content:string(none-such) '.'}", "<h1>A</h1><p>x</p>", "Ax.", 1},
           // A block that goes on over the break is of the page it begins on, and an ::after of that it ends on.
           {"h1{string-set:t content();break-before:page}h1:first-child{break-before:auto}div::before{content:string(t)}div::after{content:string(t)}", "<div><h1>A</h1><h1>B</h1></div>", "AABB", 2},
           {"h1{string-set:t content()}p::before{display:contents;content:string(t)}li::marker{content:string(t)}", "<h1>A</h1><p>x</p><ul><li>y</li></ul>", "AAxAy", 2},
           {"h1{string-set:t content()}p::before{display:block;content:string(t)}div::before{position:absolute;content:string(t)}", "<h1>A</h1><p>x</p><div>y</div>", "AAxAy", 2},
           // One string goes into another by content(): the second is right a pass after the first.
           {"h1{string-set:t content()}p{string-set:u content(before) '!'}p::before{content:string(t)}div::before{content:string(u)}", "<h1>A</h1><p>x</p><div>y</div>", "AAxA!y", 3},
           {"h1{string-set:t counter(page) '/' counter(pages)}p::before{content:string(t)}", "<h1>A</h1><p>x</p><p style='break-before:page'>x</p>", "A1/2x1/2x", 3},
       }) {
    Page p(k.body, k.sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(text_in(glay_fragment_box(glay_fragment_child(glay_layout_result_fragment(all.pages[0].result), 0))), k.want) << k.sheet;
    EXPECT_TRUE(glay_context_pages_settled(cx.c)) << k.sheet;
    EXPECT_EQ(all.passes, k.passes) << k.sheet;
    // In a layout that is not in pages no name has a value.
    GLAY_Environment env = viewport(400, 400);
    GLAY_LayoutResult * r = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &r, nullptr), GLAY_OK);
    std::string plain;
    for (const char * s = k.body; *s; s++) {
      s = *s == '<' ? strchr(s, '>') : s;
      plain += *s == '>' ? "" : std::string(1, *s);
    }
    std::string got = text_in(glay_fragment_box(glay_layout_result_fragment(r)));
    got.erase(std::remove_if(got.begin(), got.end(), [](char ch) { return ch == '.' || ch == '!'; }), got.end());
    EXPECT_EQ(got, plain) << k.sheet;
    glay_layout_result_unref(r);
    EXPECT_EQ(print(cx.c).error, "") << k.sheet;
  }
  // In what is shown out of the flow: a running element is of the page it is shown on, a footnote of that of its call.
  Page p("<h1>A</h1><b>x</b><p>y<i>n</i></p><h1 style='break-before:page'>B</h1><p>y<i>m</i></p>",
      "h1{string-set:t content()}b{position:running(h)}b::after{content:string(t)}i{float:footnote}i::after{content:string(t)}@page{@top-left{content:element(h)}}");
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(words(all.pages[0]).substr(0, 4), "[xA]");
  EXPECT_EQ(words(all.pages[1]).substr(0, 4), "[xB]");
  EXPECT_EQ(notes(all), "[nA] [mB]");
  // A change is followed.
  Page q("<h1 id=a class=k>A</h1><p>x</p>", "h1{string-set:t 'u'}.k{string-set:t 'v'}p::before{content:string(t)}");
  GLAY_StyledTree bare = *q.t();
  bare.viewport = nullptr;
  q.tree = &bare;
  Context cy(q);
  EXPECT_EQ(text_in(glay_fragment_box(glay_fragment_child(glay_layout_result_fragment(print(cy.c).pages[0].result), 0))), "Avx");
  ASSERT_EQ(gmark_tree_element_set_attribute(q.el("#a"), nullptr, nullptr, "class", "l", 1), GMARK_TREE_OK);
  q.sync();
  GLAY_Change change = {q.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cy.c, &change, 1, nullptr), GLAY_OK);
  EXPECT_EQ(text_in(glay_fragment_box(glay_fragment_child(glay_layout_result_fragment(print(cy.c).pages[0].result), 0))), "Aux");
}

// On page 1 the name is two lines long, for which there is no room there; on page 2 it is one, which fits on page 1. The text changes so many times and no more, and the
// pages say that they are not settled.
TEST(Page, AStringInTheDocumentMayNeverSettle) {
  Page p("<h1>X</h1><div id=i></div>", "@page{size:300px;margin:50px}body{font:100px/100px Ahem;orphans:1;widows:1;margin:0}h1{margin:0;font:inherit;string-set:t 'X X'}"
                                       "div{width:100px;break-inside:avoid;string-set:t 'X'}div::before{content:string(t)}");
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(all.passes, 8);
  EXPECT_FALSE(glay_context_pages_settled(cx.c));
  Printed more = print(cx.c, 400, 400, 40, nullptr, 0, 0, 4);
  Printed last = print(cx.c, 400, 400, 40, &more, 0, 0, 1);
  EXPECT_FALSE(glay_context_pages_settled(cx.c));
  EXPECT_EQ(placed(p, last), placed(p, more));
  for (const GLAY_Page & page : last.pages) {
    EXPECT_TRUE(page.stands);
  }
}

// Two circles of references: one that reads the other's text shows it (only the reference that leads round to where it is shows nothing).
TEST(Page, ACircleOfReferencesReadsAnother) {
  Page p("<p id=a title='#b' lang='#c'></p><p id=b title='#a'></p><p id=c title='#d'></p><p id=d title='#c'></p>",
      "p::before{content:attr(id) target-text(attr(title),before) target-text(attr(lang),before)}p{string-set:t content(before)}@page{@top-left{content:string(t) ' ' string(t,last)}}");
  Context cx(p);
  EXPECT_EQ(words(print(cx.c)), "[ac d]");
}

// The count of how often a string in the document may change begins again after a change of the document, and with pages of another size.
TEST(Page, AStringInTheDocumentChangesAgain) {
  Page q("<h1 id=a title=a></h1><p>x</p>", "h1{string-set:t attr(title)}p::before{content:string(t)}");
  GLAY_StyledTree bare = *q.t();
  bare.viewport = nullptr;
  q.tree = &bare;
  Context cx(q);
  for (char v = 'a'; v <= 'n'; v++) {
    ASSERT_EQ(gmark_tree_element_set_attribute(q.el("#a"), nullptr, nullptr, "title", &v, 1), GMARK_TREE_OK);
    q.sync();
    GLAY_Change change = {q.el("#a"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    EXPECT_EQ(text_in(glay_fragment_box(glay_fragment_child(glay_layout_result_fragment(print(cx.c).pages[0].result), 0))), std::string(1, v) + "x");
    EXPECT_TRUE(glay_context_pages_settled(cx.c)) << v;
  }
  // At 200px by 200px it never settles (as AStringInTheDocumentMayNeverSettle) and at 200px by 600px it does. After that each other size is one at which it may change again: where
  // the count went on from the pages of the last size, the pages at 600px wide would be two, with the text of the start.
  Page p("<h1>X</h1><div id=i></div>", "@page{margin:0}body{font:100px/100px Ahem;orphans:1;widows:1;margin:0}h1{margin:0;font:inherit;string-set:t 'X X'}"
                                       "div{width:100px;break-inside:avoid;string-set:t 'X'}div::before{content:string(t)}");
  GLAY_StyledTree still = *p.t();
  still.viewport = nullptr;
  p.tree = &still;
  Context cy(p);
  std::string got;
  for (const auto & size : std::vector<std::pair<int, int>>{{200, 200}, {200, 200}, {200, 600}, {200, 200}, {600, 200}}) {
    const Printed all = print(cy.c, size.first, size.second);
    got += std::to_string(all.pages.size()) + (glay_context_pages_settled(cy.c) ? " " : "? ");
  }
  EXPECT_EQ(got, "2? 2? 1 1? 1? ");
}

// What an element with no box of its own has before its first child is on the page that child begins.
TEST(Page, AStringInAPseudoElementWithNoBox) {
  Page p("<h1>A</h1><section><h1 style='break-before:page'>B</h1><p style='break-before:page'>s</p></section>",
      "h1{string-set:t content()}section::before{display:contents;content:string(t)}");
  Context cx(p);
  const Printed all = print(cx.c);
  ASSERT_EQ(all.error, "");
  EXPECT_EQ(text_in(glay_fragment_box(glay_fragment_child(glay_layout_result_fragment(all.pages[0].result), 0))), "ABBs");
}

// A layout that is not in pages, after one that was, shows no value in the document.
TEST(Page, AStringInTheDocumentIsOfPagesAlone) {
  Page p("<h1>A</h1><p>x</p>", "p::before{content:string(t)}h1{string-set:t content()}");
  GLAY_StyledTree bare = *p.t();
  bare.viewport = nullptr;
  p.tree = &bare;
  Context cx(p);
  for (int i = 0; i < 2; i++) {
    EXPECT_EQ(text_in(glay_fragment_box(glay_fragment_child(glay_layout_result_fragment(print(cx.c).pages[0].result), 0))), "AAx") << i;
    GLAY_Environment env = viewport(400, 400);
    GLAY_LayoutResult * r = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &r, nullptr), GLAY_OK);
    EXPECT_EQ(text_in(glay_fragment_box(glay_layout_result_fragment(r))), "Ax") << i;
    glay_layout_result_unref(r);
  }
}

// Every allocation that fails leaves an error and nothing held, but for those of a box's kept answers, without which the pages are the same.
TEST(Page, EveryAllocationMayFail) {
  for (int kind = 0; kind < 6; kind++) {
    const bool positioned = kind == 1;
    Page p(kind == 5 ? "<p>X<i>a</i><i class=q>b</i><i>c</i></p>" : kind == 4 ? "<a></a><p></p><h1 id=x>A</h1>" : kind == 3 ? "<h1>A<i>B</i></h1><p></p><u></u>" : kind == 2 ? block("i", "", "450px") + "<div style='container-type:inline-size'><div class=q>X</div></div>" :
        positioned ? "<div style='position:fixed;top:0'>X</div>" + block("i", "", "450px") + "<div style='position:absolute;top:10px'>Y<i style='position:absolute;top:500px'>Z</i></div>" :
                        block("i") + block("j", "page:a;break-before:right", "450px"), kind == 2 ? "@container (width>1px){.q{height:50px}}" :
        kind == 4 ? "a::after{content:target-counter('#x',page) target-text('#x',before)}h1::before{content:'x'}@page{@top-left{content:target-counters('#x',c,'.')}}" :
        kind == 3 ? "h1{position:running(h);string-set:s content() counter(page)}h1::before{content:'x'}p::before{content:'y' string(t);position:running(k)}u::after{content:'z'}h1::after{content:string(s)}u{display:none;string-set:t 'v'}@page{@top-left{content:element(h)}@top-right{content:string(s) string(t)}@bottom-left{content:element(k)}}" : kind == 5 ? "i{float-reference:page;float:top;height:250px;width:40px}.q{float:bottom;height:100px}" : "@page a{size:20em 300px;margin:1em}");
    size_t total = 0, quiet = 0;
    std::string whole;
    for (size_t fail = SIZE_MAX, i = 0; i <= total; fail = i++) {
      Counter counter;
      {
        Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &counter.a);
        counter.fail = fail == SIZE_MAX ? SIZE_MAX : counter.count + fail;
        Printed all = print(cx.c);
        if (fail == SIZE_MAX) {
          total = counter.count;
          EXPECT_EQ(all.pages.size(), kind == 5 ? 2u : kind >= 3 ? 1u : kind ? 2u : 4u) << all.error;
          whole = placed(p, all);
        }
        else if (counter.count > counter.fail && all.error.empty()) {
          quiet++;
          EXPECT_EQ(placed(p, all), whole) << fail;
        }
        counter.fail = SIZE_MAX;
      }
      EXPECT_EQ(counter.live, 0u) << fail;
    }
    EXPECT_LE(quiet, kind ? 12u : 4u); // the viewport, the root, the body and `i` go on, and each keeps its answers
  }
}

// The same of the list of a page that others reach.
TEST(Page, EveryAllocationOfAPagesListMayFail) {
  Page p("<div style='height:350px'></div><div style='opacity:.5;transform:translateY(20px)'>X<div style='position:relative;height:90px;overflow:clip'>Y</div></div>", "");
  Counter counter;
  Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &counter.a);
  counter.fail = SIZE_MAX;
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 2u) << all.error;
  const std::vector<const GLAY_LayoutResult *> pages = {all.pages[0].result, all.pages[1].result};
  GLAY_PaintList * list = nullptr;
  ASSERT_EQ(glay_context_paint_list_page(cx.c, pages.data(), 2, 1, &list, nullptr), GLAY_OK);
  bool other = false;
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    other = other || glay_paint_list_item(list, i)->page == 0;
  }
  EXPECT_TRUE(other) << "nothing of the first page is on the second";
  glay_paint_list_destroy(list);
  const size_t live = counter.live;
  size_t failed = 0;
  for (GLAY_Result r = GLAY_ERR_OOM; r != GLAY_OK; failed++) {
    GLAY_Error e{};
    list = nullptr;
    counter.fail = counter.count + failed;
    r = glay_context_paint_list_page(cx.c, pages.data(), 2, 1, &list, &e);
    counter.fail = SIZE_MAX;
    if (r != GLAY_OK) {
      ASSERT_EQ(r, GLAY_ERR_OOM) << said(e);
      EXPECT_EQ(list, nullptr);
      EXPECT_EQ(counter.live, live) << failed;
    }
  }
  glay_paint_list_destroy(list);
  EXPECT_GT(failed, 10u);
}

// A float after a box with a break after it is after the break, on the side the break asks for, whether anything in flow follows or not;
// and where the box is sliced, after its last slice.
TEST(Page, AFloatIsAfterTheBreakAboveIt) {
  struct Case3 {
    std::string body, at;
  };
  const std::string f = "<div id=f style='float:left;width:50px;height:80px'></div>", c = block("c");
  for (const Case3 & k : std::vector<Case3>{
           {block("z", "break-after:page") + f, "f 2:0,0+50x80 | z 1:0,0+400x20"},
           {block("z", "break-after:recto") + f, "f 3:0,0+50x80 | z 1:0,0+400x20"},
           {block("z", "break-after:recto") + f + c, "c 3:0,0+400x20 | f 3:0,0+50x80 | z 1:0,0+400x20"},
           {block("z", "break-after:recto") + f + block("c", "clear:left"), "c 3:0,80+400x20 | f 3:0,0+50x80 | z 1:0,0+400x20"},
           {block("z", "contain:size;break-after:page", "500px") + f + c, "c 3:0,0+400x20 | f 3:0,0+50x80 | z 1:0,0+400x400 2:0,0+400x100"},
           {block("z", "contain:size", "500px") + f + block("c", "break-before:page"), "c 3:0,0+400x20 | f 2:0,100+50x80 | z 1:0,0+400x400 2:0,0+400x100"},
       }) {
    Page p(k.body);
    Context cx(p);
    EXPECT_EQ(placed(p, print(cx.c), true), k.at) << k.body;
  }
}

// A box that the initial containing block contains is as far down the pages as its place is, by the area of each page before it, a page that is left
// blank for a break to the other side not counted: what comes before in the flow is no nearer to it either.
TEST(Page, APositionedBoxIsCountedByThePagesBeforeIt) {
  const std::string at = "<div id=p style='position:absolute;left:0;width:20px;height:100px;top:";
  struct Case5 {
    std::string sheet, body, at;
  };
  for (const Case5 & k : std::vector<Case5>{
           {"", block("a", "", "1100px") + at + "450px'></div>", "a 1:0,0+400x400 2:0,0+400x400 3:0,0+400x300 | p 2:0,50+20x100"},
           {"", block("a", "", "1100px") + at + "850px'></div>", "a 1:0,0+400x400 2:0,0+400x400 3:0,0+400x300 | p 3:0,50+20x100"},
           {"@page :left{margin:50px 0}", block("a", "", "1100px") + at + "750px'></div>", "a 1:0,0+400x400 2:0,50+400x300 3:0,0+400x400 | p 3:0,50+20x100"},
           {"", block("a", "", "300px") + block("b", "break-before:right", "500px") + at + "450px'></div>", "a 1:0,0+400x300 | b 3:0,0+400x400 4:0,0+400x100 | p 3:0,50+20x100"},
           {"", block("a", "", "300px") + block("b", "break-before:right", "500px") + at + "850px'></div>", "a 1:0,0+400x300 | b 3:0,0+400x400 4:0,0+400x100 | p 4:0,50+20x100"},
       }) {
    Page p(k.body, "@page{margin:0}html,body{margin:0}" + k.sheet);
    Context cx(p);
    EXPECT_EQ(placed(p, print(cx.c)), k.at) << k.sheet << k.body;
  }
}

// The columns of a container that goes on over pages. "The multi-column line" ends with the page, and the flow goes on in a new row of columns on the
// next (css-multicol-1, Pagination and Overflow Outside Multicol Containers); a box that spans them is in the row of its page. As in Chromium 159, and in Firefox 162 but for forced breaks to
// columns, which it has not, and a container in these, which it does not balance; the last five by the text alone. "It forces ensuing content into the
// next fragmentainer of the type associated with the break, breaking through as many fragmentation contexts as necessary" (css-break-4, Forced Breaks): neither
// browser takes a break to a page out of columns (Mozilla has it as bug 412563). Neither has `continue: discard`.
TEST(Page, ColumnsGoOnOnTheNextPage) {
  struct Case4 {
    std::string style, inner, at;
  };
  for (const Case4 & k : std::vector<Case4>{
           {"column-fill:balance", "<div id=a style='height:200px'></div><div id=s style='height:20px;column-span:all'></div><div id=b style='height:200px'></div>",
               "a 1:0,100+200x100 1:200,100+200x100 | b 1:0,220+200x100 1:200,220+200x100 | m 1:0,100+400x220 | s 1:0,200+400x20 | z 1:0,320+400x20"}, // balance 200 s 200
           {"column-fill:balance", "<div id=a style='height:200px'></div><div id=s style='height:20px;column-span:all'></div><div id=b style='height:800px'></div>",
               "a 1:0,100+200x100 1:200,100+200x100 | b 1:0,220+200x180 1:200,220+200x180 2:0,0+200x220 2:200,0+200x220 | m 1:0,100+400x300 2:0,0+400x220 | s 1:0,200+400x20 | z 2:0,220+400x20"}, // balance 200 s 800
           {"column-fill:balance", "<div id=a style='height:590px'></div><div id=s style='height:20px;column-span:all'></div><div id=b style='height:100px'></div>",
               "a 1:0,100+200x295 1:200,100+200x295 | b 2:0,15+200x50 2:200,15+200x50 | m 1:0,100+400x300 2:0,0+400x65 | s 1:0,395+400x5 2:0,0+400x15 | z 2:0,65+400x20"}, // balance 590 s 100
           {"column-fill:auto", "<div id=a style='height:500px'></div>",
               "a 1:0,100+200x300 1:200,100+200x200 | m 1:0,100+400x300 | z 2:0,0+400x20"}, // auto 500
           {"height:600px", "<div id=a style='height:900px'></div>",
               "a 1:0,100+200x300 1:200,100+200x300 2:0,0+200x150 2:200,0+200x150 | m 1:0,100+400x300 2:0,0+400x300 | z 2:0,300+400x20"}, // height 600: 900
           {"column-fill:balance", "<div id=a style='height:250px;break-inside:avoid'></div><div id=b style='height:250px;break-inside:avoid'></div><div id=c style='height:250px;break-inside:avoid'></div><div id=d style='height:250px;break-inside:avoid'></div><div id=e style='height:250px;break-inside:avoid'></div>",
               "a 1:0,100+200x250 | b 1:200,100+200x250 | c 2:0,0+200x250 | d 2:200,0+200x250 | e 3:0,0+200x250 | m 1:0,100+400x300 2:0,0+400x400 3:0,0+400x250 | z 3:0,250+400x20"}, // balance avoid 250s
           {"column-fill:balance", "<div id=n style='column-gap:0;columns:2;column-fill:auto'><div id=a style='height:900px'></div></div>",
               "a 1:0,100+100x225 1:100,100+100x225 1:200,100+100x225 1:300,100+100x225 | m 1:0,100+400x225 | n 1:0,100+200x225 1:200,100+200x225 | z 1:0,325+400x20"}, // balance nested 900
           {"column-fill:balance", "<div id=a style='height:100px'></div><div id=s style='height:20px;column-span:all;break-before:page'></div><div id=b style='height:100px'></div>",
               "a 1:0,100+200x50 1:200,100+200x50 | b 2:0,20+200x50 2:200,20+200x50 | m 1:0,100+400x300 2:0,0+400x70 | s 2:0,0+400x20 | z 2:0,70+400x20"}, // balance s breaks before page
           {"column-fill:balance", "<div id=a style='height:100px'></div><div id=b style='height:100px;break-before:column'></div><div id=c style='height:500px'></div>",
               "a 1:0,100+200x100 | b 1:200,100+200x100 | c 1:200,200+200x200 2:0,0+200x150 2:200,0+200x150 | m 1:0,100+400x300 2:0,0+400x150 | z 2:0,150+400x20"}, // balance column break
           {"column-fill:auto", "<div id=r style='position:relative'><div id=a style='height:300px'></div><div id=p style='position:absolute;top:0;width:10px;height:700px'></div><div id=s style='height:20px;column-span:all'></div><div id=b style='height:300px'></div></div>",
               "a 1:0,100+200x300 | b 2:0,20+200x300 | m 1:0,100+400x300 2:0,0+400x320 | p 1:0,100+10x300 2:0,20+10x380 2:200,20+10x20 | r 1:0,100+200x300 2:0,20+200x300 2:200,20+200x0 | s 2:0,0+400x20 | z 2:0,320+400x20"}, // auto p over s
           {"column-fill:auto", "<div id=n style='column-gap:0;columns:2;column-fill:auto'><div id=a style='height:300px'></div><div id=s style='height:20px;column-span:all'></div><div id=b style='height:700px'></div></div>",
               "a 1:0,100+100x150 1:100,100+100x150 | b 1:0,270+100x130 1:100,270+100x130 1:200,100+100x300 1:300,100+100x140 | m 1:0,100+400x300 | n 1:0,100+200x300 1:200,100+200x300 | s 1:0,250+200x20 | z 2:0,0+400x20"}, // auto nested s
           {"column-fill:balance", "<div id=a style='height:100px'></div><div id=s style='height:20px;column-span:all;break-after:page'></div><div id=b style='height:100px'></div>",
               "a 1:0,100+200x50 1:200,100+200x50 | b 2:0,0+200x50 2:200,0+200x50 | m 1:0,100+400x300 2:0,0+400x50 | s 1:0,150+400x20 | z 2:0,50+400x20"}, // balance s breaks after page
           {"column-fill:balance", "<div id=a style='height:100px'></div><div id=b style='height:100px;break-before:page'></div><div id=c style='height:100px'></div>",
               "a 1:0,100+200x50 1:200,100+200x50 | b 2:0,0+200x100 | c 2:200,0+200x100 | m 1:0,100+400x300 2:0,0+400x100 | z 2:0,100+400x20"}, // balance page break in a column
           {"continue:discard", "<div id=a style='height:900px'></div>",
               "a 1:0,100+200x300 1:200,100+200x300 2:0,0+200x150 2:200,0+200x150 | m 1:0,100+400x300 2:0,0+400x150 | z 2:0,150+400x20"}, // discard columns 900, auto height
           {"height:600px;continue:discard", "<div id=a style='height:200px'></div><div id=s style='height:20px;column-span:all'></div><div id=b style='height:900px'></div>",
               "a 1:0,100+200x100 1:200,100+200x100 | b 1:0,220+200x180 1:200,220+200x180 2:0,0+200x270 2:200,0+200x270 | m 1:0,100+400x300 2:0,0+400x300 | s 1:0,200+400x20 | z 2:0,300+400x20"}, // discard columns, s
           {"continue:discard", "<div id=a style='height:100px'></div><div id=b style='height:100px;break-before:page'></div>",
               "a 1:0,100+200x50 1:200,100+200x50 | b 2:0,0+200x50 2:200,0+200x50 | m 1:0,100+400x300 2:0,0+400x50 | z 2:0,50+400x20"}, // discard columns, page break
       }) {
    Page p(block("above", "", "100px") + "<div id=m style='column-gap:0;columns:2;" + k.style + "'>" + k.inner + "</div>" + block("z"));
    Context cx(p);
    const std::string got = placed(p, print(cx.c));
    EXPECT_EQ(got, k.at) << k.style << k.inner;
  }
}

// What has no version to compare, a style made from given parents or the shape a URL names, is asked again at page 1 and not between the pages, whose tokens are of its boxes.
TEST(Page, PagesGoOnWhereBoxesHaveNoVersion) {
  for (const char * sheet : {"p::first-line{color:red}", "p::first-line{text-transform:uppercase}", "u{offset-path:url(#r)}"}) {
    Page p("<svg width=0 height=0 style='display:block'><rect id=r x=30 y=0 width=50 height=20 /></svg><p>X<b>X</b></p><div id=c><u id=a></u></div><p id=b style='break-before:page'>X<b>X</b></p>",
        std::string("@page{margin:0}p{margin:0;font:20px/20px Ahem}u{display:block;width:10px;height:10px;offset-anchor:0 0;offset-rotate:0deg}") + sheet);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << sheet;
    EXPECT_EQ(all.pages.size(), 2u) << sheet;
    EXPECT_EQ(placed(p, print(cx.c)), placed(p, all)) << sheet;
  }
  // A shape that changes is seen by the next printing, though nothing told of it.
  Page p("<svg width=0 height=0 style='display:block'><path id=r d='M 20 30 L 100 30'/></svg><u></u><p style='break-before:page'>X</p>", "u{display:block;width:10px;height:10px;offset-path:url(#r)}");
  Context cx(p);
  auto moved = [&]() {
    const Printed all = print(cx.c);
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(all.pages.at(0).result)};
    std::string out;
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      const GLAY_FragmentTransform * t = glay_fragment_transform(f);
      todo.pop_back();
      out += t ? num(t->m[12]) + "," + num(t->m[13]) : "";
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    return out;
  };
  const std::string was = moved();
  EXPECT_NE(was, "");
  EXPECT_EQ(moved(), was);
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#r"), nullptr, nullptr, "d", "M 70 30 L 100 30", 16), GMARK_TREE_OK);
  p.sync();
  EXPECT_NE(moved(), was);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

const char * const kFloats = "@page{size:100px;margin:0}html,body,p{margin:0}html{font:10px/10px Ahem;orphans:1;widows:1}"
                             "i{float-reference:page;float:top;width:40px;height:20px}";

// What the pages were refused, each once.
std::string refusedOn(const Printed & all) {
  std::set<std::string> said;
  for (const GLAY_Page & p : all.pages) {
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(p.result);
    for (size_t i = 0; i < o->refusal_count; i++) {
      said.insert(o->refusals[i].feature);
    }
  }
  std::string out;
  for (const std::string & s : said) {
    out += (out.empty() ? "" : "; ") + s;
  }
  return out;
}

}

// CSS Page Floats 3, with the page as the float reference. No browser has it: the places are worked by hand. Pages of 100px, lines of 10px.
TEST(Page, FloatsAtTheTopAndFootOfAPage) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const one = "<p id=a>X</p><p id=b>X<i id=f></i></p>";
  const char * const two = "<p id=a>X<i id=f></i>X<i id=g></i></p>";
  for (const Case & k : std::vector<Case>{
           // "block-start and line-start outer edges", and the content goes on below; "block-end and line-end".
           {"", one, "a 1:0,20+100x10 | b 1:0,30+100x10 | f 1:0,0+40x20"},
           {"i{float:block-start}", one, "a 1:0,20+100x10 | b 1:0,30+100x10 | f 1:0,0+40x20"},
           {"i{float:bottom}", one, "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:60,80+40x20"},
           {"i{float:block-end;margin:2px 3px 4px 5px}", one, "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:57,76+40x20"},
           // They stack in document order, at the top and at the foot.
           {"i{height:10px}", two, "a 1:0,20+100x10 | f 1:0,0+40x10 | g 1:0,10+40x10"},
           {"i{height:10px;float:bottom}", two, "a 1:0,0+100x10 | f 1:60,80+40x10 | g 1:60,90+40x10"},
           {"i{height:10px}#g{float:bottom}", two, "a 1:0,10+100x10 | f 1:0,0+40x10 | g 1:60,90+40x10"},
           // "float-offset": from the edge, and from the float before it; a percentage of what the page has beside the float.
           {"i{float-offset:5px}", one, "a 1:0,25+100x10 | b 1:0,35+100x10 | f 1:0,5+40x20"},
           {"i{float:bottom;float-offset:5px}", one, "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:60,75+40x20"},
           {"i{float-offset:50%}", one, "a 1:0,60+100x10 | b 1:0,70+100x10 | f 1:0,40+40x20"},
           {"i{height:10px;float-offset:5px}", two, "a 1:0,30+100x10 | f 1:0,5+40x10 | g 1:0,20+40x10"},
           // A float stays on the page its anchor was on when it was taken, though it sends the anchor to the next.
           {"div{height:80px}p{break-inside:avoid}i{height:30px}", "<div id=a></div><p id=b>X<br>X<i id=f></i></p>", "a 1:0,30+100x70 2:0,0+100x10 | b 2:0,10+100x20 | f 1:0,0+40x30"},
           // What has no room beside those of a page goes to the next one, a smaller one after it may not wait, and a float no page holds has one to itself.
           {"i{height:60px}", two, "a 1:0,60+100x10 | f 1:0,0+40x60 | g 2:0,0+40x60"},
           {"i{height:60px}#g{height:10px}#f{height:95px}", "<p id=a>X</p><p id=b>X<i id=g></i><i id=f></i></p>", "a 1:0,10+100x10 | b 1:0,20+100x10 | f 2:0,0+40x95 | g 1:0,0+40x10"},
           {"i{height:150px}", "<p id=a>X<i id=f></i></p>", "a 1:0,0+100x10 | f 2:0,0+40x150"},
           // "clear" closes the page for those after it that float that way.
           {"i{height:10px}#f{clear:top}", two, "a 1:0,10+100x10 | f 1:0,0+40x10 | g 2:0,0+40x10"},
           {"i{height:10px}#f{clear:bottom}", two, "a 1:0,20+100x10 | f 1:0,0+40x10 | g 1:0,10+40x10"},
           // "float-defer": so many pages after the anchor's, or on the last there is.
           {"i{float-defer:1}p+p{break-before:page}", "<p id=a>X<i id=f></i></p><p id=b>X</p><p id=c>X</p>", "a 1:0,0+100x10 | b 2:0,20+100x10 | c 3:0,0+100x10 | f 2:0,0+40x20"},
           {"i{float-defer:2}p+p{break-before:page}", "<p id=a>X<i id=f></i></p><p id=b>X</p><p id=c>X</p>", "a 1:0,0+100x10 | b 2:0,0+100x10 | c 3:0,20+100x10 | f 3:0,0+40x20"},
           {"i{float-defer:5}", one, "a 1:0,20+100x10 | b 1:0,30+100x10 | f 1:0,0+40x20"},
           // From the last page, which the pass before counted: "-1 is the last", -2 the one before it.
           {"i{float-defer:last}p+p{break-before:page}", "<p id=a>X<i id=f></i></p><p id=b>X</p><p id=c>X</p>", "a 1:0,0+100x10 | b 2:0,0+100x10 | c 3:0,20+100x10 | f 3:0,0+40x20"},
           {"i{float-defer:-2}p+p{break-before:page}", "<p id=a>X<i id=f></i></p><p id=b>X</p><p id=c>X</p>", "a 1:0,0+100x10 | b 2:0,20+100x10 | c 3:0,0+100x10 | f 2:0,0+40x20"},
           {"i{float-defer:-5}p+p{break-before:page}", "<p id=a>X<i id=f></i></p><p id=b>X</p>", "a 1:0,20+100x10 | b 2:0,0+100x10 | f 1:0,0+40x20"},
           // The width of an automatic one is that of what is in it, as a float's is.
           {"i{width:auto;float:bottom}", "<p id=a>X<i id=f>XX XXX</i></p>", "a 1:0,0+100x10 | f 1:40,80+60x20"},
           // A ::before and an ::after are floated as an element is.
           {"#a::before{content:'';float-reference:page;float:top;width:40px;height:20px}", "<p id=a>X</p><p id=b>X</p>", "a 1:0,20+100x10 | b 1:0,30+100x10"},
           {"#b::after{content:'n';float-reference:page;float:top;width:40px;height:30px}", "<p id=a>X</p><p id=b>X</p>", "a 1:0,30+100x10 | b 1:0,40+100x10"},
           {"#a::before{content:'';float-reference:page;float:bottom;width:40px;height:90px}", "<p id=a>X</p><p id=b>X</p>", "a 1:0,0+100x10 | b 2:0,0+100x10"},
           // A ::first-letter too: the line goes on without its letter. (Its box inherits the lines of 10px.)
           {"i{float-reference:inline}#b::first-letter{float-reference:page;float:bottom;font-size:20px;line-height:20px}", "<p id=a>X</p><p id=b>XX XXXXXXXXX</p>",
               "a 1:0,0+100x10 | b 1:0,10+100x20"},
           {"i{float-reference:inline}#a::first-letter{float-reference:page;float:top;font-size:30px;line-height:30px}", "<p id=a>X</p><p id=b>X</p>", "a 1:0,30+100x0 | b 1:0,30+100x10"},
           // With no page for its reference it floats by its line, and "block-start behaves like inline-start".
           {"i{float-reference:inline;float:block-end}", one, "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:60,10+40x20"},
       }) {
    Page p(k.body, std::string(kFloats) + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(refusedOn(all), "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
  }
}

// At an inline side, "floated to the line-start and block-start outer edges", or to the line-end and block-end ones; the content wraps around
// them. No browser has it: worked by hand.
TEST(Page, FloatsAtTheSidesOfAPage) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const three = "<p id=a>XXXX XXXX</p><p id=b>XXXX<i id=f></i></p><p id=c>X</p>";
  const char * const two = "<p id=a>X<i id=f></i>X<i id=g></i></p>";
  for (const Case & k : std::vector<Case>{
           // The lines beside it are shorter: "XXXX XXXX" is nine letters and the room is six.
           {"i{float:inline-start}", three, "a 1:0,0+100x20 | b 1:0,20+100x10 | c 1:0,30+100x10 | f 1:0,0+40x20"},
           {"i{float:left}", three, "a 1:0,0+100x20 | b 1:0,20+100x10 | c 1:0,30+100x10 | f 1:0,0+40x20"},
           {"i{float:inline-end}", three, "a 1:0,0+100x10 | b 1:0,10+100x10 | c 1:0,20+100x10 | f 1:60,80+40x20"},
           {"i{float:right;margin:2px 3px 4px 5px}", three, "a 1:0,0+100x10 | b 1:0,10+100x10 | c 1:0,20+100x10 | f 1:57,76+40x20"},
           {"html{direction:rtl}i{float:left}", two, "a 1:0,0+100x10 | f 1:0,80+40x20 | g 1:40,80+40x20"},
           // Side by side, in document order, and "float-offset" along the line alone.
           {"i{height:10px;float:left}", two, "a 1:0,0+100x10 | f 1:0,0+40x10 | g 1:40,0+40x10"},
           {"i{height:10px;float:left;float-offset:5px}", "<p id=a>X<i id=f></i></p>", "a 1:0,0+100x10 | f 1:5,0+40x10"},
           {"i{height:10px;float:right;float-offset:50%}", "<p id=a>X<i id=f></i></p>", "a 1:0,0+100x10 | f 1:30,90+40x10"},
           // Under the floats at the top, over those at the foot.
           {"i{height:10px}#g{float:left}", two, "a 1:0,10+100x10 | f 1:0,0+40x10 | g 1:0,10+40x10"},
           {"i{height:10px;float:bottom}#g{float:right}", two, "a 1:0,0+100x10 | f 1:60,90+40x10 | g 1:60,80+40x10"},
           // What has no room across goes to the next page, and `clear` closes a side.
           {"i{height:10px;width:60px;float:left}", two, "a 1:0,0+100x10 | f 1:0,0+60x10 | g 2:0,0+60x10"},
           {"i{height:10px;float:left}#f{clear:left}", two, "a 1:0,0+100x10 | f 1:0,0+40x10 | g 2:0,0+40x10"},
           {"i{height:10px;float:left}#f{clear:both}", two, "a 1:0,0+100x10 | f 1:0,0+40x10 | g 2:0,0+40x10"},
           // An automatic width is that of what is in it.
           {"i{width:auto;float:right}", "<p id=a>X<i id=f>XX XXX</i></p>", "a 1:0,0+100x10 | f 1:40,80+60x20"},
       }) {
    Page p(k.body, std::string(kFloats) + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(refusedOn(all), "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
  }
}

// Footnotes are at the foot, under the floats there.
TEST(Page, FloatsAndFootnotesShareAPage) {
  Page p("<p id=a>X<i id=f></i><b id=g>n</b></p>", std::string(kFloats) + "i{float:bottom}b{float:footnote;display:block}b::footnote-marker{content:none}", false, true);
  Context cx(p);
  Printed all = print(cx.c);
  EXPECT_EQ(all.error, "");
  EXPECT_EQ(placed(p, all), "a 1:0,0+100x10 | f 1:60,70+40x20 | g 1:0,90+100x10");
}

// A page float in a page float is taken after it, on the page that shows it; a footnote in one is in that page's area; and a float in a footnote
// is on the page of the footnote's call.
TEST(Page, PageFloatsNest) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const nest = "<p id=a>X<i id=f>Y<b id=g>Z</b></i></p>";
  for (const Case & k : std::vector<Case>{
           {"b{float-reference:page;float:top;width:40px;height:10px;display:block}", nest, "a 1:0,30+100x10 | f 1:0,0+40x20 | g 1:0,20+40x10"},
           {"b{float-reference:page;float:bottom;width:40px;height:10px;display:block}", nest, "a 1:0,20+100x10 | f 1:0,0+40x20 | g 1:60,90+40x10"},
           // The one in it goes on with it, or past it.
           {"i{float-defer:1}p+p{break-before:page}b{float-reference:page;float:bottom;height:10px;display:block}", "<p id=a>X<i id=f>Y<b id=g>Z</b></i></p><p id=c>X</p>",
               "a 1:0,0+100x10 | c 2:0,20+100x10 | f 2:0,0+40x20 | g 2:90,90+10x10"},
           {"i{height:90px}b{float-reference:page;float:top;height:20px;width:40px;display:block}", nest, "a 1:0,90+100x10 | f 1:0,0+40x90 | g 2:0,0+40x20"},
           {"b{float:footnote;display:block}b::footnote-marker{content:none}", "<p id=a>X<i id=f>Y<b id=g>n</b></i></p>", "a 1:0,20+100x10 | f 1:0,0+40x20 | g 1:0,90+100x10"},
           // A ::before or an ::after in one, or in a footnote, is taken as an element there is.
           {"#f::after{content:'n';float-reference:page;float:top;width:40px;height:10px}b{display:none}", nest, "a 1:0,30+100x10 | f 1:0,0+40x20"},
           // (It takes its 65px at the foot: there is no room for a second paragraph beside it.)
           {"b{display:block}b::before{content:'n';float-reference:page;float:bottom;width:40px;height:65px}", "<p id=a>X<i id=f>Y<b id=g>Z</b></i></p><p id=c>X</p>",
               "a 1:0,20+100x10 | c 2:0,0+100x10 | f 1:0,0+40x20 | g 1:0,10+40x10"},
           {"b{float:footnote;display:block}b::footnote-marker{content:none}i{height:10px}", "<p id=a>X<b>n<i id=f></i></b></p>", "a 1:0,10+100x10 | f 1:0,0+40x10"},
       }) {
    Page p(k.body, std::string(kFloats) + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(refusedOn(all), "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
  }
}

// In vertical text the floats at block-start and block-end are at the sides of the page, and those at an inline side at its top and foot.
TEST(Page, PageFloatsInVerticalText) {
  struct Case {
    const char * sheet, * at;
  };
  const char * const body = "<p id=a>X<i id=f></i></p>";
  for (const Case & k : std::vector<Case>{
           // vertical-rl: block-start is the right, and the lines go down.
           {"i{float:block-start}", "a 1:50,0+10x100 | f 1:60,0+40x20"},
           {"i{float:right}", "a 1:50,0+10x100 | f 1:60,0+40x20"},
           {"i{float:block-end}", "a 1:90,0+10x100 | f 1:0,80+40x20"},
           {"i{float:inline-start}", "a 1:90,0+10x100 | f 1:60,0+40x20"},
           {"i{float:top}", "a 1:90,0+10x100 | f 1:60,0+40x20"},
           {"i{float:bottom}", "a 1:90,0+10x100 | f 1:0,80+40x20"},
           {"html{writing-mode:vertical-lr}i{float:block-start}", "a 1:40,0+10x100 | f 1:0,0+40x20"},
       }) {
    Page p(body, std::string(kFloats) + "html{writing-mode:vertical-rl}" + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(refusedOn(all), "") << k.sheet;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet;
  }
}

// `float-reference: column` puts a page float at the top, the foot or a side of the column its anchor is in (CSS Page Floats 3, 3.1); the column's
// content has what room is left. Worked by hand: columns 50px wide, lines of 10px, floats of 40 by 20.
TEST(Page, FloatsOfAColumn) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const one = "<section><p id=a>X<i id=f></i></p><p id=b>X</p></section>";
  const char * const later = "<section><p>X</p><p>X</p><p>X</p><p>X</p><p>X</p><p>X</p><p id=a>X<i id=f></i></p></section>";
  for (const Case & k : std::vector<Case>{
           {"", one, "a 1:0,20+50x10 | b 1:0,30+50x10 | f 1:0,0+40x20"},
           {"i{float:bottom}", one, "a 1:0,0+50x10 | b 1:0,10+50x10 | f 1:10,40+40x20"},
           {"", later, "a 1:50,20+50x10 | f 1:50,0+40x20"},
           {"i{float:bottom}", later, "a 1:50,0+50x10 | f 1:60,40+40x20"},
           {"i{float:inline-start;width:20px}", one, "a 1:0,0+50x10 | b 1:0,10+50x10 | f 1:0,0+20x20"},
           {"i{float:inline-end;width:20px}", one, "a 1:0,0+50x10 | b 1:0,10+50x10 | f 1:30,40+20x20"},
           // No room beside the first one: the next column has the second.
           {"i{height:40px}", "<section><p id=a>X<i id=f></i><i id=g></i></p><p id=b>X</p></section>", "a 1:0,40+50x10 | b 1:0,50+50x10 | f 1:0,0+40x40 | g 1:50,0+40x40"},
           {"section{height:auto;column-fill:balance}", one, "a 1:0,20+50x10 | b 1:50,0+50x10 | f 1:0,0+40x20"},
           {"section{height:auto;column-fill:balance}i{float:bottom}", one, "a 1:0,0+50x10 | b 1:50,0+50x10 | f 1:10,10+40x20"},
           // Deferred by one column.
           {"i{float-defer:1}", one, "a 1:0,0+50x10 | b 1:0,10+50x10 | f 1:50,0+40x20"},
           // Not in columns it is a line's float.
           {"section{columns:auto;height:auto}", one, "a 1:0,0+100x10 | b 1:0,10+100x10 | f 1:0,0+40x20"},
       }) {
    Page p(k.body, std::string(kFloats) + "section{columns:2;column-gap:0;column-fill:auto;height:60px}i{float-reference:column;display:block}" + k.sheet,
        false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(refusedOn(all), "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet << k.body;
  }
}

// `float-defer` counts columns over the pages: a page has two here, each of ten lines. Where the flow ends first, its last column takes the float.
TEST(Page, AColumnsFloatIsDeferredOverThePages) {
  std::string lines, few;
  for (int i = 0; i < 45; i++) {
    lines += "<p>X</p>";
    few += i < 25 ? "<p>X</p>" : "";
  }
  const std::string long_one = "<section><p>X<i id=f></i></p>" + lines + "</section>", ends = "<section><p>X<i id=f></i></p>" + few + "</section>",
                    brief = "<section><p>X<i id=f></i></p></section>";
  struct Case {
    const char * sheet;
    const std::string & body;
    const char * at;
  };
  for (const Case & k : std::vector<Case>{
           {"i{float-defer:1}", long_one, "f 1:50,0+40x20"},
           {"i{float-defer:2}", long_one, "f 2:0,0+40x20"},
           {"i{float-defer:3}", long_one, "f 2:50,0+40x20"},
           {"i{float-defer:4}", long_one, "f 3:0,0+40x20"},
           {"i{float-defer:5}", ends, "f 2:50,0+40x20"},
           {"i{float-defer:9}", ends, "f 2:50,0+40x20"},
           // Columns that hold nothing else, the ones before the float's empty.
           {"section{columns:4}i{width:20px;float-defer:2}", brief, "f 1:50,0+20x20"},
       }) {
    Page p(k.body.c_str(), std::string(kFloats) + "section{columns:2;column-gap:0;column-fill:auto}i{float-reference:column;display:block}" + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet;
    EXPECT_EQ(refusedOn(all), "") << k.sheet;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet;
    Printed again = print(cx.c, 400, 400, 40, &all);
    EXPECT_EQ(placed(p, again), k.at) << k.sheet;
  }
}

// Floats of many sizes in the columns of many heights: the pages end, and every float is shown once.
TEST(Page, EveryFloatOfTheColumnsIsShownOnce) {
  uint32_t seed = 11;
  const auto draw = [&seed](uint32_t below) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 16) % below;
  };
  const char * const ways[] = {"top", "bottom", "inline-start", "inline-end"};
  for (int round = 0; round < 60; round++) {
    const uint32_t n = 1 + draw(6), height = 40 + 10 * draw(8);
    std::string body = "<section><p>x", styles;
    for (uint32_t i = 0; i < n; i++) {
      for (uint32_t k = draw(5); k; k--) {
        body += "<br>x";
      }
      body += "<i id=f" + std::to_string(i) + "></i>";
      styles += "#f" + std::to_string(i) + "{float:" + ways[draw(4)] + ";height:" + std::to_string(10 + 10 * draw(8)) + "px;width:" + std::to_string(20 + 10 * draw(3)) +
          "px" + (draw(6) ? "" : ";float-defer:" + std::to_string(1 + draw(5))) + "}";
      if (!draw(3)) {
        body += "</p><p>y";
      }
    }
    body += "</p></section>";
    const std::string sheet = std::string("section{columns:2;column-gap:0;") + (draw(2) ? "column-fill:auto;height:" + std::to_string(height) + "px" : "") +
        "}i{float-reference:column;display:block}@page{size:100px}" + styles;
    Page p(body, std::string(kFloats) + sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c, 400, 400, 40);
    ASSERT_EQ(all.error, "") << round << sheet << body;
    std::vector<size_t> shown(n, 0);
    for (const GLAY_Page & page : all.pages) {
      std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(page.result)};
      while (!todo.empty()) {
        const GLAY_Fragment * f = todo.back();
        todo.pop_back();
        const GLAY_Box * box = glay_fragment_box(f);
        for (uint32_t i = 0; box && glay_box_pseudo(box) == GLAY_PSEUDO_NONE && i < n; i++) {
          shown[i] += glay_box_node(box) == p.el(("#f" + std::to_string(i)).c_str());
        }
        for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
          todo.push_back(glay_fragment_child(f, i));
        }
      }
    }
    const std::string refused = refusedOn(all);
    for (uint32_t i = 0; refused.empty() && i < n; i++) {
      EXPECT_EQ(shown[i], 1u) << i << " of " << round << " " << sheet << body;
    }
  }
}

// `snap-block` floats a box that the flow puts near the top or the foot of its float reference to that edge, and `snap-inline` near a side (CSS Page
// Floats 3, 3.2); others stay in the flow. Worked by hand: a page of ten lines, a box of 40 by 10.
TEST(Page, FloatsThatSnap) {
  struct Case {
    const char * sheet, * body, * at;
  };
  const char * const early = "<p id=a>X</p><div id=f></div><p id=b>X</p>";
  const char * const mid = "<p id=a>X</p><p>X</p><p>X</p><p>X</p><div id=f></div><p id=b>X</p>";
  const char * const late = "<p id=a>X</p><p>X</p><p>X</p><p>X</p><p>X</p><p>X</p><p>X</p><p>X</p><div id=f></div><p id=b>X</p>";
  for (const Case & k : std::vector<Case>{
           {"", early, "a 1:0,10+100x10 | b 1:0,20+100x10 | f 1:0,0+40x10"},
           {"", mid, "a 1:0,0+100x10 | b 1:0,50+100x10 | f 1:0,40+40x10"},
           {"", late, "a 1:0,0+100x10 | b 1:0,80+100x10 | f 1:60,90+40x10"},
           {"#f{float:snap-block(5em)}", mid, "a 1:0,0+100x10 | b 1:0,40+100x10 | f 1:60,90+40x10"},
           {"#f{float:snap-block(5em, start)}", mid, "a 1:0,10+100x10 | b 1:0,50+100x10 | f 1:0,0+40x10"},
           {"#f{float:snap-block(5em, end)}", mid, "a 1:0,0+100x10 | b 1:0,40+100x10 | f 1:60,90+40x10"},
           /* The distance is any length: 50px reaches the foot from the box, 49px does not. */
           {"#f{float:snap-block(calc(4em + 10px), end)}", mid, "a 1:0,0+100x10 | b 1:0,40+100x10 | f 1:60,90+40x10"},
           {"#f{float:snap-block(calc(4em + 9px), end)}", mid, "a 1:0,0+100x10 | b 1:0,50+100x10 | f 1:0,40+40x10"},
           {"#f{font-size:5px;float:snap-block(10em, end)}", mid, "a 1:0,0+100x10 | b 1:0,40+100x10 | f 1:60,90+40x10"},
           {"#f{float:snap-block(5lh, end)}", mid, "a 1:0,0+100x10 | b 1:0,40+100x10 | f 1:60,90+40x10"},
           {"#f{zoom:2;width:20px;height:5px;float:snap-block(25px, end)}", mid, "a 1:0,0+100x10 | b 1:0,40+100x10 | f 1:60,90+40x10"},
           {"#f{float:snap-block(0px)}", early, "a 1:0,0+100x10 | b 1:0,20+100x10 | f 1:0,10+40x10"},
           {"#f{float-reference:inline}", early, "a 1:0,0+100x10 | b 1:0,20+100x10 | f 1:0,10+40x10"},
           /* In vertical text the blocks go across the page and the lines down it. */
           {"html{writing-mode:vertical-rl}#f{width:10px;height:40px;float:snap-block(5em, start)}", mid, "a 1:80,0+10x100 | b 1:40,0+10x100 | f 1:90,0+10x40"},
           {"html{writing-mode:vertical-rl}#f{width:10px;height:40px;float:snap-block(5em)}", mid, "a 1:90,0+10x100 | b 1:50,0+10x100 | f 1:0,60+10x40"},
           {"html{writing-mode:vertical-rl}#f{width:10px;height:40px;float:snap-inline}", mid, "a 1:90,0+10x100 | b 1:50,0+10x100 | f 1:90,0+10x40"},
           {"html{writing-mode:vertical-rl}#f{width:10px;height:40px}", mid, "a 1:90,0+10x100 | b 1:40,0+10x100 | f 1:50,0+10x40"},
           {"#f{float:snap-inline}", mid, "a 1:0,0+100x10 | b 1:0,40+100x10 | f 1:0,0+40x10"},
           {"section{columns:2;column-gap:0;column-fill:auto;height:60px}#f{float-reference:column}", "<section><p id=a>X</p><div id=f></div><p id=b>X</p></section>", "a 1:0,10+50x10 | b 1:0,20+50x10 | f 1:0,0+40x10"},
       }) {
    Page p(k.body, std::string(kFloats) + "#f{float:snap-block;float-reference:page;width:40px;height:10px}" + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, "") << k.sheet << k.body;
    EXPECT_EQ(refusedOn(all), "") << k.sheet << k.body;
    EXPECT_EQ(placed(p, all), k.at) << k.sheet << k.body;
  }
}

TEST(Page, PageFloatsThatAreNotBuiltAreRefused) {
  struct Case {
    const char * sheet, * want;
  };
  for (const Case & k : std::vector<Case>{
           {"i b::first-letter{float-reference:page;float:top}b{display:block}", "a page float that is a ::first-letter in a page float or a footnote"},
       }) {
    Page p("<div><p>X<i>m<b>n</b></i></p></div>", std::string(kFloats) + k.sheet, false, true);
    Context cx(p);
    Printed all = print(cx.c);
    EXPECT_EQ(all.error, std::string(k.want) + ": The document uses a feature that is not supported yet") << k.sheet;
  }
}

// A page's paint list has what its floats show.
TEST(Page, APageFloatIsPainted) {
  Page p("<p>X<i id=f></i></p>", std::string(kFloats) + "i{background:red}", false, true);
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 1u) << all.error;
  const GLAY_LayoutResult * page = all.pages[0].result;
  GLAY_PaintList * list = nullptr;
  ASSERT_EQ(glay_context_paint_list_page(cx.c, &page, 1, 0, &list, nullptr), GLAY_OK);
  size_t drawn = 0;
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * item = glay_paint_list_item(list, i);
    drawn += item->box && glay_box_node(item->box) == p.el("#f");
  }
  glay_paint_list_destroy(list);
  EXPECT_GT(drawn, 0u);
}

// And what the floats of its columns show.
TEST(Page, AColumnsFloatIsPainted) {
  Page p("<section><p>X<i id=f></i></p></section>", std::string(kFloats) + "section{columns:2}i{float-reference:column;background:red}", false, true);
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 1u) << all.error;
  const GLAY_LayoutResult * page = all.pages[0].result;
  GLAY_PaintList * list = nullptr;
  ASSERT_EQ(glay_context_paint_list_page(cx.c, &page, 1, 0, &list, nullptr), GLAY_OK);
  size_t drawn = 0;
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * item = glay_paint_list_item(list, i);
    drawn += item->box && glay_box_node(item->box) == p.el("#f");
  }
  glay_paint_list_destroy(list);
  EXPECT_GT(drawn, 0u);
}

// What the paint list of one page reads of the boxes is kept for the next page's: every page lists the same a second time, and a
// document that is changed and laid out again is listed as it is now, not as it was read before.
TEST(Page, ThePaintListsOfPagesFollowTheDocumentThatIsLaidOutAgain) {
  Page p("<div id=a style='height:150px'></div><div id=b style='height:150px'></div>",
      "@page{size:300px 200px;margin:0}html,body{margin:0}div{width:100px;background:red}");
  Context cx(p);
  Printed all = print(cx.c);
  ASSERT_EQ(all.pages.size(), 2u) << all.error;
  const std::string before = painted(p, cx, all);
  EXPECT_EQ(painted(p, cx, all), before);
  const std::string style = "height:150px;position:relative;left:30px";
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "style", style.c_str(), style.size()), GMARK_TREE_OK);
  p.sync();
  const GLAY_Change change = {p.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  Printed again = print(cx.c);
  ASSERT_EQ(again.pages.size(), 2u) << again.error;
  const std::string after = painted(p, cx, again);
  EXPECT_NE(after, before);
  Context fresh(p);
  Printed anew = print(fresh.c);
  EXPECT_EQ(after, painted(p, fresh, anew));
}

// A grid in pages that are let go keeps no item's layout from one page to the next, and lays each again for its page: the same
// fragments, over items divided across pages, items over several rows, subgrids, baselines, auto and percentage tracks and
// block sizes, orthogonal items, footnotes, and grid lanes.
TEST(Page, AGridInPagesLaidItemByItemAgainIsTheSameGrid) {
  const std::string words = "XXXX XX XXXXXX XXX XX XXXX XXXXX XX XXX XXXXXXX XX XXXX ";
  const struct {
    const char * name;
    std::string sheet;
    std::string body;
  } cases[] = {
      {"divided items in auto rows", ".g{display:grid;grid-template-columns:auto 40px 30%}",
          [&] {
            std::string s;
            for (int i = 0; i < 40; i++) {
              s += "<div>" + (i % 5 == 2 ? words + words + words : words.substr(0, 10 + i % 7 * 5)) + "</div>";
            }
            return s;
          }()},
      {"items over several rows", ".g{display:grid;grid-template-columns:1fr 1fr 1fr;grid-auto-flow:dense}.s{grid-row:span 4}.t{grid-row:span 2;height:45px}",
          [&] {
            std::string s;
            for (int i = 0; i < 40; i++) {
              s += i % 6 == 1 ? "<div class=s>" + words + words + "</div>" : i % 6 == 4 ? "<div class=t>XX</div>" : "<div>" + words.substr(0, 12 + i % 4 * 6) + "</div>";
            }
            return s;
          }()},
      {"subgrids", ".g{display:grid;grid-template-columns:30px 1fr 1fr}.u{display:grid;grid-row:span 3;grid-column:span 2;grid-template-rows:subgrid;grid-template-columns:subgrid}",
          [&] {
            std::string s;
            for (int i = 0; i < 12; i++) {
              s += "<div class=u><div>XX</div><div>" + words.substr(0, 20 + i % 3 * 10) + "</div><div>X</div><div>" + words + "</div><div>XX</div><div>XX</div></div><div>XX</div><div>XXX XX</div><div>X</div>";
            }
            return s;
          }()},
      {"baselines", ".g{display:grid;grid-template-columns:1fr 1fr 1fr;align-items:baseline}.b{font-size:20px;line-height:24px}.l{align-self:last baseline}.p{padding-top:7px}",
          [&] {
            std::string s;
            for (int i = 0; i < 45; i++) {
              s += std::string("<div class=") + (i % 3 == 0 ? "b" : i % 3 == 1 ? "l" : "p") + ">" + words.substr(0, 6 + i % 9 * 4) + "</div>";
            }
            return s;
          }()},
      {"percentages", ".g{display:grid;grid-template-columns:25% auto;grid-auto-rows:minmax(30px,auto)}.h{height:100%;background:silver}.i{height:50%}.m{margin:5% 0 3% 2%}.e{align-self:end;padding-top:4%}",
          [&] {
            std::string s;
            for (int i = 0; i < 30; i++) {
              s += i % 3 == 0 ? "<div><div class=h>XX</div></div>" : i % 3 == 1 ? "<div class=m>" + words + "<div class=i>X</div></div>" : "<div class=e>XXX</div>";
            }
            return s;
          }()},
      {"orthogonal, ratio, footnotes, nested",
          ".g{display:grid;grid-template-columns:1fr 1fr}.o{writing-mode:vertical-rl}.r{aspect-ratio:2;background:silver}.n{display:grid;grid-template-columns:1fr 1fr}.f{float:footnote}",
          [&] {
            std::string s;
            for (int i = 0; i < 36; i++) {
              s += i % 6 == 0   ? "<div class=o>XX XXX</div>"
                  : i % 6 == 1 ? "<div class=r></div>"
                  : i % 6 == 2 ? "<div class=n><div>XX XX</div><div>" + words + "</div><div>X</div></div>"
                  : i % 12 == 3 ? "<div>XX<span class=f>XXX</span> XX</div>"
                               : "<div style='position:relative'>" + words.substr(0, 25) + "<div style='position:absolute;top:0;right:0'>X</div></div>";
            }
            return s;
          }()},
      {"rows broken by force and avoided", ".g{display:grid;grid-template-columns:1fr 1fr;row-gap:6px}.k{break-before:page}.v{break-inside:avoid}.a{break-after:avoid}",
          [&] {
            std::string s;
            for (int i = 0; i < 40; i++) {
              s += std::string("<div class='") + (i == 17 ? "k" : i % 5 == 3 ? "v" : i % 7 == 4 ? "a" : "") + "'>" + words.substr(0, 15 + i % 5 * 8) + "</div>";
            }
            return s;
          }()},
      {"grid lanes", ".g{display:grid-lanes;grid-template-columns:1fr 1fr 1fr;gap:4px}.w{grid-column:span 2}",
          [&] {
            std::string s;
            for (int i = 0; i < 40; i++) {
              s += std::string("<div") + (i % 9 == 5 ? " class=w" : "") + ">" + words.substr(0, 8 + i % 8 * 6) + "</div>";
            }
            return s;
          }()},
  };
  for (const auto & c : cases) {
    SCOPED_TRACE(c.name);
    Page p("<div class=g>" + c.body + "</div><p>XX</p>", "body{margin:0;font:10px/10px Ahem}@page{size:160px 100px;margin:5px}" + c.sheet, false, true);
    Context kept(p, false);
    Context let_go(p, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, nullptr, false, true);
    const Printed a = print(kept.c, 160, 100, 200);
    const Printed b = print(let_go.c, 160, 100, 200);
    ASSERT_EQ(a.error, "");
    ASSERT_EQ(b.error, "");
    ASSERT_GT(a.pages.size(), 3u);
    EXPECT_EQ(b.passes, a.passes);
    EXPECT_EQ(every(b), every(a));
    // Its items were laid more often: they were let go.
    EXPECT_GT(glay_context_stats(let_go.c).layouts, glay_context_stats(kept.c).layouts);
    const Printed again = print(let_go.c, 160, 100, 200);
    ASSERT_EQ(again.error, "");
    EXPECT_EQ(every(again), every(a));
  }
}
