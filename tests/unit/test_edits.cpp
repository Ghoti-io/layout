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

// Edits of the content (design.md §12, "The result cache"): text nodes' data, child lists and classes, at every depth of
// random documents whose elements are of every kind that box generation treats in a way of its own. After every edit the
// boxes and the layout of the context that was told of it equal those of a new context. Then, by name, the edits that reach
// boxes outside the parent they were made in, and those that do not.

#include "../recycler.h"
#include "../test_helpers.h"

#include <ghoti.io/layout/paint.h>
#include <ghoti.io/layout/run.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <vector>

extern "C" { // (box_internal.h has a flexible array member, which C++ has none of)
GLAY_BoxTree * glay__box_tree(const GLAY_Box * box);
GLAY_Box * glay__box_line_twin(const GLAY_Box * box);
}

namespace {

const char * const kSheet =
    "html{font:10px/10px Ahem} body{width:200px} ul,ol,p,fieldset,legend{margin:0;padding:0} fieldset,legend{border:1px solid}"
    ".bl{display:block} .in{display:inline} .co{display:contents} .no{display:none} .ib{display:inline-block} .ro{display:flow-root}"
    ".li{display:list-item} .is{list-style:decimal inside} .ri{display:run-in}"
    ".tb{display:table} .it{display:inline-table} .tg{display:table-row-group} .th{display:table-header-group} .tr{display:table-row}"
    ".td{display:table-cell} .tc{display:table-caption} .cl{display:table-column}"
    ".rb{display:ruby} .kr{display:block ruby} .rt{display:ruby-text} .ba{display:ruby-base}"
    ".fx{display:flex} .fi{display:inline-flex} .gd{display:grid} .lb{display:-webkit-box} .od{order:-1}"
    ".fl::first-line{font-size:20px} .fe::first-letter{font-size:30px} .ff::first-letter{float:left;padding:1px}"
    ".cr{counter-reset:k 3} .rv{counter-reset:reversed(k)} .ci{counter-increment:k} .cn::before{content:counter(k,lower-roman) ' '}"
    ".cs::after{content:counters(k,'.')} .st{contain:style}"
    ".lr{counter-reset:list-item} .ls{counter-reset:list-item 4} .rl{counter-reset:reversed(list-item)} .mk::marker{content:counters(list-item,'.') ' '}"
    "body{quotes:'X' 'XX' 'XXX' 'XXXX'} .qo::before{content:open-quote} .qc::after{content:close-quote}"
    ".di::details-content{display:inline} .dc::details-content{display:contents} button{appearance:none;font:inherit;padding:0}"
    ".be::before{content:'XX '} .af::after{content:'';display:block;height:3px}"
    ".rq::before{display:run-in;content:'R '} .rw::after{display:block;content:'W'} .bfc{overflow:hidden}"
    ".bb{break-before:page} .av{break-inside:avoid} .into{flow-into:x} .from{flow-from:x;width:90px;height:25px} .tx::after{content:target-text(url(#t))}"
    ".l{float:left} .r{float:right} .ab{position:absolute} .fd{position:fixed;top:3px} .re{position:relative;top:1px}"
    ".mc{columns:2;column-gap:4px} .pr{white-space:pre} .lc{line-clamp:2} .sk{content-visibility:hidden} .vr{writing-mode:vertical-rl;height:50px}"
    ".sc{overflow:auto;height:40px} .gr{overflow:auto;height:40px;scroll-marker-group:after} .sm::scroll-marker{content:'X'} .mc::column::scroll-marker{content:'X'} .mc.sm{overflow:hidden;scroll-marker-group:before;height:20px}"
    ".cq{container-type:inline-size} @container (min-width:100px){.qq{margin-left:3px}.qq::before{content:'X'}}"
    ".h{height:7px} .w{width:60px} .p{padding:2px} .m{margin:5px 0} .f{font-size:20px}";

const char * const kClasses[] = {"bl", "in", "co", "co", "no", "ib", "ro", "li", "is", "ri", "tb", "it", "tg", "th", "tr", "td", "td", "tc", "cl",
    "rb", "kr", "rt", "ba", "fx", "fi", "gd", "lb", "od", "fl", "fe", "ff", "cr", "rv", "ci", "cn", "cs", "st", "lr", "lr", "ls", "rl", "mk", "qo", "qc", "be", "af", "di", "dc", "l", "r",
    "ab", "fd", "re", "mc", "pr", "lc", "sk", "vr", "sc", "gr", "sm", "h", "w", "p", "m", "f", "cq", "cq", "qq", "qq", "", "", "", "", "", ""};

const char * const kTags[] = {"div", "div", "div", "div", "p", "span", "span", "span", "b", "q", "ul", "ol", "li", "table", "tbody", "tr", "td",
    "ruby", "rt", "br", "fieldset", "legend", "details", "details", "summary", "button", "object"};

const char * const kTexts[] = {"X", "XX XXX X", " ", "", "\n", "'", " XXXX ", "XXXXXXXXXXXXXXXXXXXXXXXX", "XX XX XX XX XX XX XX XX XX XX XX XX"};

// Documents with nothing in them that reaches from one element's content to another's, where generating one alone is what
// happens to an edit (GLAY_ContextOptions::restyles_reported).
const char * const kPlainClasses[] = {"bl", "bl", "in", "co", "no", "ib", "ro", "tb", "tg", "tr", "td", "tc", "rb", "rt", "fx", "gd", "od", "l", "r",
    "ab", "fd", "re", "mc", "pr", "lc", "sk", "vr", "sc", "li", "li", "is", "lr", "lr", "ls", "rl", "mk", "h", "w", "p", "m", "f", "cq", "cq", "qq", "qq", "fl", "fe", "ff",
    "", "", "", "", "", ""};
const char * const kPlainTags[] = {"div", "div", "div", "div", "div", "p", "span", "span", "b", "br", "ul", "li", "li", "table", "tbody", "tr", "td",
    "object"};
// Run-ins among blocks that take them in and blocks that do not.
const char * const kRunInClasses[] = {"bl", "bl", "bl", "in", "co", "no", "ib", "ro", "ri", "ri", "ri", "ri", "rq", "rw", "af", "be", "bfc", "l", "ab", "li",
    "fl", "fe", "h", "w", "p", "m", "f", "", "", "", "", "", "", "", ""};

// Pages: what counts, floats to a page or is named is left to the directed tests.
const char * const kPagedClasses[] = {"bl", "bl", "bl", "in", "co", "no", "ib", "ro", "tb", "tr", "td", "rb", "rt", "fx", "gd", "l", "r", "ab", "re", "mc",
    "pr", "sc", "bb", "av", "bfc", "h", "w", "p", "m", "f", "fl", "fe", "", "", "", "", "", "", "", ""};
const char * const kPagedTags[] = {"div", "div", "div", "div", "div", "p", "span", "span", "b", "br", "table", "tbody", "tr", "td", "object"};

// Named flows: a few elements go into the flow, and a few are its regions.
const char * const kFlowClasses[] = {"bl", "bl", "bl", "bl", "bl", "bl", "in", "co", "no", "ib", "ro", "fx", "tb", "td", "l", "ab", "re", "mc", "li", "h", "w",
    "p", "m", "f", "fl", "", "", "", "", "", "", "", "", "", "", "", "", "into", "from"};

// What the random documents are made of: everything; what does not reach from one element's content to another's; or
// that and one thing that does, in the parts of a document that do not hold it.
enum Mix { kFull, kPlain, kRunIn, kPaged, kFlows, kRefs, kMixes };
Mix g_mix = kFull;
bool g_plain = false; // every mix but kFull

const char * a_class(std::mt19937 & rng);

template <size_t N> const char * one(std::mt19937 & rng, const char * const (&of)[N]) {
  return of[rng() % N];
}

const char * a_class(std::mt19937 & rng) {
  switch (g_mix) {
  case kRunIn: return one(rng, kRunInClasses);
  case kPaged: return one(rng, kPagedClasses);
  case kFlows: return one(rng, kFlowClasses);
  case kRefs: return rng() % 8 ? one(rng, kPlainClasses) : "tx";
  case kPlain: return one(rng, kPlainClasses);
  default: return one(rng, kClasses);
  }
}

using Node = GMARK_Tree_Node;

bool is_text(const Node * n) {
  return gmark_tree_node_kind(n) == GMARK_TREE_KIND_TEXT;
}

std::string data(const Node * n) {
  size_t length = 0;
  const char * s = gmark_tree_node_data(n, &length);
  return s ? std::string(s, length) : std::string();
}

Node * text_node(Page & p, const std::string & s) {
  Node * n = nullptr;
  EXPECT_EQ(gmark_tree_create_text(p.markup, s.data(), s.size(), &n), GMARK_TREE_OK);
  return n;
}

void set_class(Node * n, const std::string & cls) {
  EXPECT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "class", cls.data(), cls.size()), GMARK_TREE_OK);
}

Node * element(Page & p, const char * tag, const std::string & cls) {
  Node * n = nullptr;
  EXPECT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_HTML, nullptr, tag, &n), GMARK_TREE_OK);
  set_class(n, cls);
  return n;
}

// One of the kinds of element there are; half of the details are open.
Node * any_element(std::mt19937 & rng, Page & p, const std::string & cls) {
  const char * tag = g_mix == kPaged ? one(rng, kPagedTags) : g_plain ? one(rng, kPlainTags) : one(rng, kTags);
  Node * n = element(p, tag, cls);
  if (std::string(tag) == "details" && rng() % 2) {
    EXPECT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "open", "", 0), GMARK_TREE_OK);
  }
  return n;
}

void insert(Node * parent, Node * child, Node * before = nullptr) {
  EXPECT_EQ(gmark_tree_insert_before(parent, child, before), GMARK_TREE_OK);
}

// The document under `n`, for a failure to print.
std::string written(const Node * n) {
  if (is_text(n)) {
    return data(n);
  }
  GMARK_Tree_Attribute a{}, o{};
  const bool any = gmark_tree_element_get_attribute(n, nullptr, "class", &a) && a.value_length;
  const std::string name = gmark_tree_element_local_name(n);
  const bool open = gmark_tree_element_get_attribute(n, nullptr, "open", &o);
  std::string s = "<" + name + (open ? " open" : "") + (any ? " class='" + std::string(a.value, a.value_length) + "'" : "") + ">";
  for (const Node * k = gmark_tree_node_first_child(n); k; k = gmark_tree_node_next_sibling(k)) {
    s += written(k);
  }
  return s + "</" + name + ">";
}

// What a layout made: a line for each box, in tree order, and one for each fragment and each item of the paint list.
struct Made {
  GLAY_Result result = GLAY_ERR_INTERNAL;
  std::string said;
  std::vector<std::string> boxes, places;
  std::vector<const void *> nodes; // each box's node
  std::vector<size_t> parents;     // each box's parent, by its place in 'boxes' (the first box's: its own)
  size_t count = 0;                // of the box tree
  bool operator==(const Made & o) const {
    return result == o.result && said == o.said && boxes == o.boxes && nodes == o.nodes && places == o.places;
  }
};

// The first line that differs.
std::string apart(const Made & a, const Made & b) {
  if (a.result != b.result || a.said != b.said) {
    return "result " + std::to_string(a.result) + " (" + a.said + ") and " + std::to_string(b.result) + " (" + b.said + ")";
  }
  for (int part = 0; part < 2; part++) {
    const std::vector<std::string> & x = part ? a.places : a.boxes, & y = part ? b.places : b.boxes;
    for (size_t i = 0; i < x.size() || i < y.size(); i++) {
      if (i >= x.size() || i >= y.size() || x[i] != y[i]) {
        return (i < x.size() ? x[i] : "nothing") + "\nand\n" + (i < y.size() ? y[i] : "nothing");
      }
    }
  }
  return "the nodes";
}

void add_boxes(const GLAY_Box * top, Made * out, std::map<const GLAY_Box *, size_t> * at) {
  std::vector<const GLAY_Box *> todo(1, top);
  while (!todo.empty()) {
    const GLAY_Box * b = todo.back();
    todo.pop_back();
    size_t length = 0, kids = 0;
    const char * text = glay_box_text(b, &length);
    std::vector<const GLAY_Box *> children;
    for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k), kids++) {
      children.push_back(k);
    }
    (*at)[b] = out->boxes.size();
    out->nodes.push_back(glay_box_node(b));
    const auto up = glay_box_parent(b) ? at->find(glay_box_parent(b)) : at->end(); // (a page's root has a parent that is not shown)
    out->parents.push_back(up != at->end() ? up->second : 0);
    out->boxes.push_back(std::string("box ") + (glay_box_anonymous(b) ? "anonymous " : "") + (glay_box_mode(b)->name ? glay_box_mode(b)->name : "?") +
        " pseudo " + std::to_string(glay_box_pseudo(b)) + " children " + std::to_string(kids) + (glay_box_first_line_style(b) ? " first line" : "") +
        (text ? " \"" + std::string(text, length) + "\"" : ""));
    todo.insert(todo.end(), children.rbegin(), children.rend());
    if (const GLAY_Box * twin = glay__box_line_twin(b)) {
      todo.push_back(twin);
    }
  }
}

std::string places(std::initializer_list<GLAY_Unit> units) {
  std::string s;
  for (GLAY_Unit u : units) {
    s += " " + std::to_string(glay_unit_to_raw(u));
  }
  return s;
}

// What one result shows, added to `out`: the boxes where `at` does not have them, the fragments and the paint list.
void add_result(const Context & cx, GLAY_LayoutResult * res, Made * into, std::map<const GLAY_Box *, size_t> * seen) {
  Made & out = *into;
  std::map<const GLAY_Box *, size_t> & at = *seen;
  GLAY_PaintList * list = nullptr;
  GLAY_Error e{};
  const GLAY_Fragment * top = glay_layout_result_fragment(res);
  if (!at.count(glay_fragment_box(top))) {
    add_boxes(glay_fragment_box(top), &out, &at);
    out.count = glay_box_tree_count(glay__box_tree(glay_fragment_box(top)));
  }
  const auto name = [&](const GLAY_Box * b) {
    auto found = at.find(b);
    return found == at.end() ? std::string(b ? "a box not in the tree" : "none") : std::to_string(found->second) + " " + out.boxes[found->second];
  };
  std::vector<const GLAY_Fragment *> todo(1, top);
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_LogicalSize s = glay_fragment_size(f);
    const GLAY_LogicalRect v = glay_fragment_overflow(f);
    std::string line = "fragment of " + name(glay_fragment_box(f)) + ":" +
        places({s.inline_size, s.block_size, v.offset.inline_offset, v.offset.block_offset, v.size.inline_size, v.size.block_size}) + ", children";
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      line += places({o.inline_offset, o.block_offset}) + ";";
    }
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      todo.push_back(glay_fragment_child(f, i));
    }
    out.places.push_back(line);
  }
  EXPECT_EQ(glay_context_paint_list(cx.c, res, &list, &e), GLAY_OK) << (e.message ? e.message : "");
  for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    out.places.push_back("paint " + std::to_string(it->kind) + " " + std::to_string(it->phase) + " of " + name(it->box) + ":" +
        places({it->rect.x, it->rect.y, it->rect.width, it->rect.height}));
  }
  glay_paint_list_destroy(list);
}

bool g_paged = false; // lay() lays out in pages

Made lay(const Context & cx, const GLAY_Environment & env) {
  Made out;
  std::map<const GLAY_Box *, size_t> at;
  GLAY_Error e{};
  if (!g_paged) {
    GLAY_LayoutResult * res = nullptr;
    out.result = glay_context_layout(cx.c, &env, &res, &e);
    if (out.result != GLAY_OK) {
      out.said = std::string(e.message ? e.message : "") + " " + (e.field ? e.field : "");
      return out;
    }
    add_result(cx, res, &out, &at);
    glay_layout_result_unref(res);
  }
  else {
    // What only later pages know is used when the pages are laid out again (glay_context_pages_settled()), and what an
    // earlier layout found is kept, so a layout is compared once it has settled, or at its sixth pass where it does not.
    for (int pass = 0; pass < 6; pass++) {
      std::vector<GLAY_Page> pages;
      out = Made();
      at.clear();
      out.result = GLAY_OK;
      while (out.result == GLAY_OK && pages.size() < 200) {
        GLAY_PageInput in{};
        GLAY_Page page{};
        in.size = sizeof in;
        page.size = sizeof page;
        in.number = static_cast<uint32_t>(pages.size() + 1);
        in.width = U(240);
        in.height = U(90);
        in.after = pages.empty() ? nullptr : pages.back().next;
        out.result = glay_context_layout_page(cx.c, &in, &env, &page, &e);
        if (out.result != GLAY_OK) {
          out.said = std::string(e.message ? e.message : "") + " " + (e.field ? e.field : "");
          break;
        }
        pages.push_back(page);
        out.places.push_back("page " + std::to_string(in.number));
        add_result(cx, page.result, &out, &at);
        if (!page.next) {
          break;
        }
      }
      for (GLAY_Page & p : pages) {
        glay_page_release(&p);
      }
      if (out.result != GLAY_OK || glay_context_pages_settled(cx.c)) {
        break;
      }
    }
  }
  std::vector<std::string> refused = cx.refused.features;
  std::sort(refused.begin(), refused.end());
  for (const std::string & feature : refused) {
    out.places.push_back("refused " + feature);
  }
  return out;
}

} // namespace

namespace {

// Up to `*left` nodes in random elements, `deep` elements deep and more, into `parent`.
void grow(std::mt19937 & rng, Page & p, Node * parent, int deep, int * left) {
  const int kids = 1 + int(rng() % 3);
  for (int i = 0; i < kids && *left > 0; i++) {
    --*left;
    if (rng() % 5 < 2) {
      insert(parent, text_node(p, one(rng, kTexts)));
      continue;
    }
    std::string cls = a_class(rng);
    if (rng() % 4 == 0) {
      cls += std::string(" ") + a_class(rng);
    }
    Node * n = any_element(rng, p, cls);
    insert(parent, n);
    if (deep > 1) {
      grow(rng, p, n, deep - 1, left);
    }
  }
}

struct At {
  Node * node;
  size_t depth;
};

// The text nodes and the elements under the body, which is itself at depth 0.
void gather(Node * n, size_t depth, std::vector<At> * texts, std::vector<At> * elements) {
  (is_text(n) ? texts : elements)->push_back({n, depth});
  for (Node * k = gmark_tree_node_first_child(n); k; k = gmark_tree_node_next_sibling(k)) {
    gather(k, depth + 1, texts, elements);
  }
}

// One of them, each depth there is as likely as another, so that the few deep nodes are edited as often as the many others.
At pick(std::mt19937 & rng, const std::vector<At> & of, size_t least = 0) {
  std::map<size_t, std::vector<At>> by;
  for (const At & a : of) {
    if (a.depth >= least) {
      by[a.depth].push_back(a);
    }
  }
  if (by.empty()) {
    return {nullptr, 0};
  }
  auto level = by.begin();
  std::advance(level, rng() % by.size());
  return level->second[rng() % level->second.size()];
}

Node * a_child(std::mt19937 & rng, Node * parent) {
  std::vector<Node *> kids(1, nullptr);
  for (Node * k = gmark_tree_node_first_child(parent); k; k = gmark_tree_node_next_sibling(k)) {
    kids.push_back(k);
  }
  return kids[rng() % kids.size()];
}

bool holds(const Node * outer, const Node * n) {
  while (n && n != outer) {
    n = gmark_tree_node_parent(n);
  }
  return n != nullptr;
}

constexpr size_t kDepths = 7;

enum Kind { kText, kInsertText, kInsertElement, kRemove, kMove, kClass, kKinds };
const char * const kKindNames[] = {"text", "insert text", "insert element", "remove", "move", "class"};

struct Edit {
  Kind kind;
  size_t depth; // of the parent whose content it changes, or of the element restyled
};

// One random edit of the page, and what a caller reports of it. False where there is nothing to make it of.
bool edit(std::mt19937 & rng, Page & p, Edit * made, std::vector<GLAY_Change> * changes) {
  std::vector<At> texts, elements;
  gather(p.el("body"), 0, &texts, &elements);
  const unsigned roll = rng() % 12;
  const Kind kind = roll < 4 ? kText : roll < 6 ? kInsertText : roll < 8 ? kInsertElement : roll < 9 ? kRemove : roll < 10 ? kMove : kClass;
  made->kind = kind;
  switch (kind) {
  case kText: {
    const At t = pick(rng, texts);
    if (!t.node) {
      return false;
    }
    const std::string s = one(rng, kTexts);
    EXPECT_EQ(gmark_tree_node_set_data(t.node, s.data(), s.size()), GMARK_TREE_OK);
    made->depth = t.depth - 1;
    changes->push_back({t.node, GLAY_CHANGE_TEXT});
    return true;
  }
  case kInsertText:
  case kInsertElement: {
    const At at = pick(rng, elements);
    Node * child = nullptr;
    if (kind == kInsertText) {
      child = text_node(p, one(rng, kTexts));
    }
    else {
      int left = 6;
      child = any_element(rng, p, a_class(rng));
      grow(rng, p, child, 2, &left);
    }
    insert(at.node, child, a_child(rng, at.node));
    made->depth = at.depth;
    changes->push_back({at.node, GLAY_CHANGE_CHILDREN});
    return true;
  }
  case kRemove:
  case kMove: {
    std::vector<At> all = elements;
    all.insert(all.end(), texts.begin(), texts.end());
    const At at = pick(rng, all, 1);
    if (!at.node) {
      return false;
    }
    Node * from = gmark_tree_node_parent(at.node), * to = nullptr;
    if (kind == kMove) {
      to = pick(rng, elements).node;
      if (holds(at.node, to)) {
        return false;
      }
    }
    EXPECT_EQ(gmark_tree_remove(at.node), GMARK_TREE_OK);
    changes->push_back({from, GLAY_CHANGE_CHILDREN});
    if (to) {
      insert(to, at.node, a_child(rng, to));
      changes->push_back({to, GLAY_CHANGE_CHILDREN});
    }
    made->depth = at.depth - 1;
    return true;
  }
  default: {
    const At at = pick(rng, elements, 1);
    if (!at.node) {
      return false;
    }
    set_class(at.node, a_class(rng));
    made->depth = at.depth;
    changes->push_back({at.node, GLAY_CHANGE_STYLE});
    return true;
  }
  }
}

// The style versions of every element under `n`: its own, its ::before's and its ::after's.
using Versions = std::map<const Node *, std::vector<uint64_t>>;
void versions(Page & p, Node * n, Versions * out) {
  if (is_text(n)) {
    return;
  }
  for (GLAY_Pseudo pseudo : {GLAY_PSEUDO_NONE, GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER}) {
    GMARK_CSS_Computed_Style * s = nullptr;
    uint64_t v = 0;
    EXPECT_EQ(p.t()->style(p.t()->user, n, pseudo, &s, &v, nullptr), GLAY_OK);
    gmark_css_computed_free(s);
    (*out)[n].push_back(v);
  }
  for (Node * k = gmark_tree_node_first_child(n); k; k = gmark_tree_node_next_sibling(k)) {
    versions(p, k, out);
  }
}

// What a caller that keeps GLAY_ContextOptions::restyles_reported reports besides the edit itself: every element whose style moved.
void report_moved(Page & p, const Versions & before, std::vector<GLAY_Change> * changes) {
  Versions after;
  versions(p, p.el("body"), &after);
  for (const auto & a : after) {
    const auto b = before.find(a.first);
    if (b != before.end() && b->second != a.second) {
      changes->push_back({const_cast<Node *>(a.first), GLAY_CHANGE_STYLE});
    }
  }
}

} // namespace

// Every edit, wherever it is made, lays out as from scratch. No edit generates more boxes than there are, for each time the tree is
// generated.
class RandomEdits : public ::testing::TestWithParam<std::tuple<unsigned, bool, int>> {};

TEST_P(RandomEdits, EqualScratchAtEveryDepth) {
  const unsigned seed = std::get<0>(GetParam());
  const bool promised = std::get<1>(GetParam()); // GLAY_ContextOptions::restyles_reported, checked
  g_mix = Mix(std::get<2>(GetParam()));
  g_plain = g_mix != kFull;
  g_paged = g_mix == kPaged;
  size_t compared = 0, one_build = 0, lists = 0, changed[kKinds][kDepths] = {};
  // The population: edits that changed what is laid out, of each kind, and of the content at every depth. (Deep edits are rare: a series
  // that has not met enough of them goes on.)
  const auto of_kind = [&](int kind) {
    return std::accumulate(changed[kind], changed[kind] + kDepths, size_t{0});
  };
  const auto content = [&](size_t depth) {
    size_t of = 0;
    for (int kind = 0; kind < kKinds; kind++) {
      of += kind == kClass ? 0 : changed[kind][depth];
    }
    return of;
  };
  constexpr size_t kOfKind = 10, kOfText = 2, kContent = 12;
  const auto enough = [&] {
    bool all = true;
    for (int kind = 0; kind < kKinds; kind++) {
      all = all && of_kind(kind) >= kOfKind;
    }
    for (size_t depth = 0; depth < kDepths; depth++) {
      all = all && changed[kText][depth] >= kOfText && content(depth) >= kContent;
    }
    return all;
  };
  for (unsigned seq = 0; seq < 30 || (seq < 120 && !enough()); seq++) {
    std::mt19937 rng(seq < 30 ? seed * 30 + seq + 7001 : seq * 1000003u + seed);
    Page p("", kSheet);
    int left = 45;
    while (left > 0) {
      grow(rng, p, p.el("body"), int(kDepths) + 1, &left);
    }
    if (g_mix == kFlows) {
      // A region and something in its flow, at places where most of the document is beside them.
      for (const char * cls : {"from", "into"}) {
        Node * n = element(p, "div", cls);
        insert(n, text_node(p, "XX XX"));
        insert(p.el("body"), n, a_child(rng, p.el("body")));
      }
    }
    if (g_mix == kRefs) {
      Node * n = element(p, "div", "tx");
      insert(p.el("body"), n, a_child(rng, p.el("body")));
      std::vector<At> texts, elements;
      gather(p.el("body"), 0, &texts, &elements);
      EXPECT_EQ(gmark_tree_element_set_attribute(pick(rng, elements, 2).node ? pick(rng, elements, 2).node : n, nullptr, nullptr, "id", "t", 1), GMARK_TREE_OK);
    }
    p.sync();
    RecycledContext inc(p, false, GLAY_DOCUMENT_NO_QUIRKS, promised);
    const GLAY_Environment env = viewport(300, 400, 1);
    Made last = lay(inc, env);
    for (int step = 0; step < 20; step++) {
      const std::string before = written(p.el("body"));
      std::vector<Edit> edits;
      std::vector<GLAY_Change> changes;
      Versions styles;
      if (promised) {
        versions(p, p.el("body"), &styles);
      }
      for (int n = rng() % 5 ? 1 : 3; n > 0; n--) {
        Edit e{};
        if (edit(rng, p, &e, &changes)) {
          edits.push_back(e);
        }
      }
      p.sync();
      if (promised) {
        report_moved(p, styles, &changes);
      }
      ASSERT_EQ(glay_context_changed(inc.c, changes.data(), changes.size(), nullptr), GLAY_OK);
      inc.refused.features.clear();
      const GLAY_ContextStats was = glay_context_stats(inc.c);
      const Made got = lay(inc, env);
      const GLAY_ContextStats is = glay_context_stats(inc.c);
      Context scratch(p, false);
      const Made want = lay(scratch, env);
      ASSERT_TRUE(got == want) << "sequence " << seq << " step " << step << " " << (edits.empty() ? "" : kKindNames[edits[0].kind]) << ":\n"
                               << before << "\nbecame\n" << written(p.el("body")) << "\n" << apart(got, want);
      ASSERT_EQ(want.result, GLAY_OK) << want.said << "\n" << written(p.el("body"));
      const GLAY_ContextStats fresh = glay_context_stats(scratch.c);
      // (A reversed counter's value is known when the tree has been made once: until then there is no number to take a first letter from.)
      // (The pages' own boxes are in trees of their own, and so are a flow's fragment boxes: the count is not of them.)
      const bool uncounted = g_paged || g_mix == kFlows;
      ASSERT_TRUE(uncounted || fresh.boxes <= fresh.box_builds * want.count);
      if (fresh.box_builds == 1) {
        ASSERT_TRUE(uncounted || fresh.boxes == want.count);
        one_build++;
      }
      // (A content generated alone and then found to reach further is generated twice. A layout that generates the tree a second
      // time makes the first one with as many scroll markers for columns as the last layout had, so those may be more than the
      // tree of the edited document has, by no more than the last tree's boxes.)
      const uint64_t builds = std::max<uint64_t>(is.box_builds - was.box_builds, 1);
      // (And content generated with the answers a query container gave before is made again where they differ.)
      ASSERT_TRUE(uncounted || is.boxes - was.boxes <=
          (builds + promised) * want.count + (builds - 1 + is.container_passes - was.container_passes) * last.count);
      if (edits.size() == 1 && !(got == last)) {
        changed[edits[0].kind][std::min(edits[0].depth, kDepths - 1)]++;
      }
      last = got;
      lists += is.list_builds - was.list_builds;
      compared++;
    }
  }
  // (A population: what was generated alone, so that a slip back to making everything is seen. The documents here hold much that
  // makes everything: counters, quotes, run-ins, ::first-line.)
  std::printf("lists: %zu\n", lists);
  EXPECT_TRUE(promised || lists == 0);
  // (Pages, named flows and cross-references make every box.)
  if (promised && g_plain && !g_paged && std::get<2>(GetParam()) < kFlows) {
    EXPECT_GE(lists, 100u);
  }
  g_plain = false;
  g_mix = kFull;
  g_paged = false;
  EXPECT_GE(compared, 600u);
  // (A flow with regions is walked for twice, so few of its layouts make one tree.)
  EXPECT_GE(one_build, std::get<2>(GetParam()) == kFlows ? 0u : 100u);
  size_t all = 0;
  for (int kind = 0; kind < kKinds; kind++) {
    EXPECT_GE(of_kind(kind), kOfKind) << kKindNames[kind];
    all += of_kind(kind);
  }
  for (size_t depth = 0; depth < kDepths; depth++) {
    EXPECT_GE(changed[kText][depth], kOfText) << "text at depth " << depth;
    EXPECT_GE(content(depth), kContent) << "content at depth " << depth;
  }
  std::printf("edits: %zu layouts compared with scratch, %zu after one edit that changed them\n", compared, all);
}

// Seeds 79 and 84 have documents no fresh layout could be made of, and 143 an edit under a container query on a table cell.
// Seed 184 has an edit after which the first tree of a layout, made with the markers the columns had before it, is the larger.
// Seeds 8, 9, 10, 32, 43, 49, 50, 88, 113 and 185 have edits beside boxes that count, or under inline boxes blocks have broken,
// where a box may not be kept or walked from.
// Seeds 74, 121, 310 and 320 once failed in a layout of their own: a line clamp's ellipsis, a ruby annotation's atomic inline,
// a run-in that scrolls, and a divided annotation. Seeds 8, 17, 29, 30 and 44 have a cross-reference that an edit brings
// to content generated alone, 12 a paged document that settles at a second pass, and 43 a restyle that takes a run-in
// ::before away.
INSTANTIATE_TEST_SUITE_P(Documents, RandomEdits, ::testing::Combine(::testing::Values(0u, 1u, 2u, 3u, 8u, 9u, 10u, 12u, 17u, 29u, 30u, 32u, 43u, 44u, 49u, 50u, 74u, 79u, 84u, 88u, 113u, 121u, 143u, 184u, 185u, 310u, 320u), ::testing::Bool(), ::testing::Range(0, int(kMixes))));

// With the promise checked, a style that moved and was not reported fails the layout and names the element.
TEST(Edits, AnUnreportedRestyleFailsTheCheckedPromise) {
  for (bool promised : {false, true}) {
    Page p("<div id=a>X</div><div><i id=b>X</i></div>", kSheet);
    RecycledContext inc(p, false, GLAY_DOCUMENT_NO_QUIRKS, promised);
    const GLAY_Environment env = viewport(300, 400, 1);
    ASSERT_EQ(lay(inc, env).result, GLAY_OK);
    set_class(p.el("#b"), "w");
    set_class(p.el("#a"), "p");
    p.sync();
    const GLAY_Change one{p.el("#a"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.c, &one, 1, nullptr), GLAY_OK);
    GLAY_LayoutResult * result = nullptr;
    GLAY_Error error{};
    const GLAY_Result r = glay_context_layout(inc.c, &env, &result, &error);
    if (promised) {
      EXPECT_EQ(r, GLAY_ERR_INVALID);
      EXPECT_STREQ(error.field, "restyles_reported");
      EXPECT_EQ(error.node, p.el("#b"));
      // Reported, the same edit is laid out.
      const GLAY_Change two{p.el("#b"), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(inc.c, &two, 1, nullptr), GLAY_OK);
      const Made got = lay(inc, env);
      Context scratch(p, false);
      const Made want = lay(scratch, env);
      EXPECT_TRUE(got == want) << apart(got, want);
    }
    else {
      EXPECT_EQ(r, GLAY_OK);
    }
    glay_layout_result_unref(result);
  }
}

namespace {

// A page of `count` paragraphs, the middle one #p.
std::string paragraphs(size_t count) {
  std::string body;
  for (size_t i = 0; i < count; i++) {
    body += i == count / 2 ? "<div id=p>X <b>XX</b> X</div>" : "<div>X <b>XX</b> X</div>";
  }
  return body;
}

// An allocator that counts the bytes it holds.
struct Held {
  size_t bytes = 0;
  std::map<void *, size_t> of;
  GLAY_Allocator a{};
  static void * take(void * ctx, void * p, size_t n) {
    Held * h = static_cast<Held *>(ctx);
    if (p) {
      h->bytes -= h->of[p];
      h->of.erase(p);
    }
    void * q = std::realloc(p, n ? n : 1);
    h->of[q] = n;
    h->bytes += n;
    return q;
  }
  Held() {
    a.ctx = this;
    a.malloc_fn = [](void * ctx, size_t n) { return take(ctx, nullptr, n); };
    a.calloc_fn = [](void * ctx, size_t n, size_t each) {
      void * q = take(ctx, nullptr, n * each);
      std::memset(q, 0, n * each);
      return q;
    };
    a.realloc_fn = [](void * ctx, void * p, size_t n) { return take(ctx, p, n); };
    a.free_fn = [](void * ctx, void * p) {
      Held * h = static_cast<Held *>(ctx);
      if (p) {
        h->bytes -= h->of[p];
        h->of.erase(p);
        std::free(p);
      }
    };
  }
};

// Edits `p`'s content once as `change` says, lays out, and returns whether the result is a new context's.
bool equals_scratch(Page & p, Context & inc, const GLAY_Change & change, const GLAY_Change * also = nullptr) {
  const GLAY_Environment env = viewport(300, 400, 1);
  p.sync();
  EXPECT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
  if (also) {
    EXPECT_EQ(glay_context_changed(inc.c, also, 1, nullptr), GLAY_OK);
  }
  inc.refused.features.clear();
  const Made got = lay(inc, env);
  Made want;
  {
    Context scratch(p, false);
    want = lay(scratch, env);
  }
  EXPECT_EQ(got.result, GLAY_OK) << got.said;
  EXPECT_TRUE(got == want) << apart(got, want);
  return got == want;
}

Context * promised_context(const Page & p, const GLAY_Allocator * allocator = nullptr) {
  return new Context(p, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, allocator, true);
}

} // namespace

// An edit in one paragraph makes that paragraph's boxes and no others, however many paragraphs there are.
TEST(Edits, ALetterGeneratesItsParagraphAlone) {
  uint64_t boxes[2][3], layouts[2][3];
  for (int size = 0; size < 2; size++) {
    Page p(paragraphs(size ? 200 : 20), kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
    Node * para = p.el("#p");
    Node * first = gmark_tree_node_first_child(para);
    for (int step = 0; step < 3; step++) {
      const GLAY_ContextStats was = glay_context_stats(inc->c);
      GLAY_Change change{first, GLAY_CHANGE_TEXT};
      if (step == 0) {
        ASSERT_EQ(gmark_tree_node_set_data(first, "XXX ", 4), GMARK_TREE_OK);
      }
      else {
        change = {para, GLAY_CHANGE_CHILDREN};
        if (step == 1) {
          insert(para, element(p, "div", "h"));
        }
        else {
          ASSERT_EQ(gmark_tree_remove(gmark_tree_node_last_child(para)), GMARK_TREE_OK);
        }
      }
      ASSERT_TRUE(equals_scratch(p, *inc, change)) << step;
      const GLAY_ContextStats is = glay_context_stats(inc->c);
      EXPECT_EQ(is.box_builds, was.box_builds) << step;
      EXPECT_EQ(is.list_builds, was.list_builds + 1) << step;
      boxes[size][step] = is.boxes - was.boxes;
      layouts[size][step] = is.layouts - was.layouts;
    }
  }
  for (int step = 0; step < 3; step++) {
    EXPECT_EQ(boxes[0][step], boxes[1][step]) << step;
    // (And the other paragraphs are not laid out again.)
    EXPECT_EQ(layouts[0][step], layouts[1][step]) << step;
  }
}

// A float's content generated alone keeps the other results, but not that of an empty line the float now stands beside.
TEST(Edits, ALineBesideAFloatFollowsTheTextPutIntoIt) {
  Page p("<div class=l id=f></div><div><span></span></div>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  Node * f = p.el("#f");
  const GLAY_ContextStats was = glay_context_stats(inc->c);
  insert(f, text_node(p, "X"));
  ASSERT_TRUE(equals_scratch(p, *inc, {f, GLAY_CHANGE_CHILDREN}));
  EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1);
}

// What reaches from one element's content to another's makes all the boxes, whether the document held it or the edit brings it.
TEST(Edits, WhatReachesMakesEverything) {
  const struct {
    const char * body, * what;
  } cases[] = {{"<div class=gr><div id=p>X</div></div>", "a marker group"}};
  for (const auto & k : cases) {
    Page p(k.body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK) << k.what;
    Node * target = gmark_tree_node_first_child(p.el("#p"));
    ASSERT_EQ(gmark_tree_node_set_data(target, "XX", 2), GMARK_TREE_OK);
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    ASSERT_TRUE(equals_scratch(p, *inc, {target, GLAY_CHANGE_TEXT})) << k.what;
    EXPECT_GE(glay_context_stats(inc->c).box_builds, was.box_builds + 1) << k.what;
    EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds) << k.what;
  }
  // Brought by the edit: found when the content has been generated, and all is made. A counter from outside it.
  const struct {
    const char * body, * cls;
  } brought[] = {{"<div class=cr></div><div id=p>X</div><div>X</div>", "ci"}};
  for (const auto & k : brought) {
    Page p(k.body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
    Node * n = element(p, "div", k.cls);
    insert(n, text_node(p, "X"));
    insert(p.el("#p"), n);
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    ASSERT_TRUE(equals_scratch(p, *inc, {p.el("#p"), GLAY_CHANGE_CHILDREN})) << k.cls;
    EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds + 1) << k.cls;
  }
}

// Run-ins elsewhere leave an edit generating its own content alone. A box that took a sequence in is not made alone, and
// is not kept beside an edit; neither is one that a waiting sequence comes to.
TEST(Edits, RunInsStayWhereAnEditDoesNotReach) {
  const GLAY_Environment env = viewport(300, 400, 1);
  const struct {
    const char * body, * what;
  } cases[] = {{"<b class=ri>R </b><div>X</div><div id=p>X</div>", "a run-in elsewhere"},
      {"<div id=q><b class=ri>R </b><div id=p>X</div></div>", "the box that took it"},
      {"<div id=q><b class=ri>R </b><div><div id=p>X</div></div></div>", "the box that took it further in"},
      {"<div id=q><div class=rq><div id=p>X</div></div></div>", "a run-in ::before that goes into a child"},
      {"<div><b class=ri>R </b><div>X</div><div><div id=p>X</div></div></div>", "beside the box that took it"}};
  for (const auto & k : cases) {
    Page p(k.body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, env).result, GLAY_OK) << k.what;
    Node * target = gmark_tree_node_first_child(p.el("#p"));
    for (const char * text : {"XX XX", "", "XXXX"}) {
      ASSERT_EQ(gmark_tree_node_set_data(target, text, std::strlen(text)), GMARK_TREE_OK);
      const GLAY_ContextStats was = glay_context_stats(inc->c);
      ASSERT_TRUE(equals_scratch(p, *inc, {target, GLAY_CHANGE_TEXT})) << k.what;
      EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds) << k.what;
      EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1) << k.what;
    }
  }
  // A run-in put before a box that stands, and taken away again.
  for (const char * body : {"<div id=p><div>X</div></div>", "<div id=p><div class=ro>X</div><div>X</div></div>",
           "<div id=p><div><div>X</div></div></div>"}) {
    Page p(body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, env).result, GLAY_OK) << body;
    Node * at = p.el("#p");
    Node * n = element(p, "b", "ri");
    insert(n, text_node(p, "R "));
    insert(at, n, gmark_tree_node_first_child(at));
    ASSERT_TRUE(equals_scratch(p, *inc, {at, GLAY_CHANGE_CHILDREN})) << body;
    Node * l = element(p, "div", "l");
    insert(at, l, gmark_tree_node_next_sibling(n));
    ASSERT_TRUE(equals_scratch(p, *inc, {at, GLAY_CHANGE_CHILDREN})) << body;
    ASSERT_EQ(gmark_tree_remove(n), GMARK_TREE_OK);
    ASSERT_TRUE(equals_scratch(p, *inc, {at, GLAY_CHANGE_CHILDREN})) << body;
  }
}

// An item put first in an ordered list, or taken out again, changes every number: the items are kept and their outside
// markers written anew. Where content reads the number, inside the item or in a marker of the sheet's own, the item is
// made again.
TEST(Edits, RenumberedItemsKeepTheirContent) {
  const GLAY_Environment env = viewport(300, 2000, 1);
  const struct {
    const char * list, * sheet;
    bool kept;
  } cases[] = {{"ol", "", true}, {"ol", "li::marker{content:'(' counter(list-item) ') '}", false},
      {"ol", "li{list-style-position:inside}", false}, {"ol", "li div::before{content:counter(list-item)}", false}, {"ul", "", true}};
  std::string items;
  for (int i = 0; i < 20; i++) {
    items += "<li><div>X</div><div>X</div><div>X</div><div>X</div></li>";
  }
  for (const auto & k : cases) {
    Page p(std::string("<") + k.list + " id=u>" + items + "</" + k.list + ">", std::string(kSheet) + k.sheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
    Node * u = p.el("#u");
    Node * li = element(p, "li", "");
    insert(li, text_node(p, "X"));
    insert(u, li, gmark_tree_node_first_child(u));
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN})) << k.list << k.sheet;
    if (k.kept) {
      EXPECT_LT(glay_context_stats(inc->c).boxes - was.boxes, 80u) << k.list << k.sheet;
    }
    else {
      EXPECT_GE(glay_context_stats(inc->c).boxes - was.boxes, 80u) << k.list << k.sheet;
    }
    ASSERT_EQ(gmark_tree_remove(li), GMARK_TREE_OK);
    ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN})) << k.list << k.sheet;
  }
}

// What keeps a renumbered item from being kept as it is: a letter taken from it, a change in it, and a run-in that has
// come to wait for it.
TEST(Edits, RenumberedItemsAreMadeAgainWhereKeepingIsNotEnough) {
  const GLAY_Environment env = viewport(300, 400, 1);
  const std::string items = "<li><div>AB</div></li><li><div>CD</div></li><li><div id=l>EF</div></li>";
  for (const char * sheet : {"", "li::first-letter{font-size:30px}", "li div::first-letter{font-size:30px}"}) {
    Page p("<ol id=u>" + items + "</ol>", std::string(kSheet) + sheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
    Node * u = p.el("#u");
    Node * li = element(p, "li", "");
    insert(li, text_node(p, "X"));
    insert(u, li, gmark_tree_node_first_child(u));
    Node * text = gmark_tree_node_first_child(p.el("#l"));
    ASSERT_EQ(gmark_tree_node_set_data(text, "XXXXX", 5), GMARK_TREE_OK);
    const GLAY_Change also{text, GLAY_CHANGE_TEXT};
    ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN}, &also)) << sheet;
  }
  for (const char * list : {"ol", "ul"}) {
    Page p(std::string("<") + list + " id=u>" + items + "</" + list + ">", kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
    Node * u = p.el("#u");
    Node * run = element(p, "div", "ri");
    insert(run, text_node(p, "R "));
    insert(u, run, gmark_tree_node_first_child(u));
    ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN})) << list;
    Node * li = element(p, "li", "");
    insert(u, li, run);
    ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN})) << list;
  }
}

// An item with a ::first-line or ::first-letter of its own is made again when its number moves, and one that a run-in
// sequence waits for is made rather than put back, which leaves the sequence where it waits and the list alone made.
TEST(Edits, RenumberedOrWaitedForItemsAreMadeAgain) {
  const GLAY_Environment env = viewport(300, 2000, 1);
  std::string items;
  for (int i = 0; i < 20; i++) {
    items += "<li></li>";
  }
  for (const char * sheet : {"li::first-line{font-size:20px}", "li::first-letter{font-size:30px}"}) {
    Page p("<ol id=u>" + items + "</ol>", std::string(kSheet) + sheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
    Node * u = p.el("#u");
    insert(u, element(p, "li", ""), gmark_tree_node_first_child(u));
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN})) << sheet;
    EXPECT_GE(glay_context_stats(inc->c).boxes - was.boxes, 20u) << sheet;
  }
  Page p("<ul id=u><li>XX</li></ul>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
  Node * u = p.el("#u");
  Node * run = element(p, "b", "ri");
  insert(run, text_node(p, "R "));
  insert(u, run, gmark_tree_node_first_child(u));
  const GLAY_ContextStats was = glay_context_stats(inc->c);
  ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN}));
  EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds);
  EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1);
}

// A ::first-line, a ::first-letter, a query container and a box of the top layer elsewhere leave an edit generating its
// own content alone; in the content of the element that has the pseudo-element, the content is that element's parent's.
TEST(Edits, FirstLinesLettersAndContainersElsewhereDoNotMakeEverything) {
  const struct {
    const char * body, * what;
  } cases[] = {{"<div class=fl>X</div><div id=p>X</div>", "a ::first-line elsewhere"},
      {"<div class=fe>X</div><div id=p>X</div>", "a ::first-letter elsewhere"},
      {"<div class=ff>X</div><div id=p>X</div>", "a floated ::first-letter elsewhere"},
      {"<div><div class=fe id=p>X</div></div>", "its own ::first-letter"},
      {"<div><div class=fl id=p>X</div></div>", "its own ::first-line"},
      {"<div class=cq><div class=qq>X</div></div><div id=p>X</div>", "a container elsewhere"},
      {"<div class=cq><div class=qq id=p>X</div></div>", "a container above"}};
  for (const auto & k : cases) {
    Page p(k.body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK) << k.what;
    Node * target = gmark_tree_node_first_child(p.el("#p"));
    for (const char * text : {"XX XX", "", "XXXX"}) {
      ASSERT_EQ(gmark_tree_node_set_data(target, text, std::strlen(text)), GMARK_TREE_OK);
      const GLAY_ContextStats was = glay_context_stats(inc->c);
      ASSERT_TRUE(equals_scratch(p, *inc, {target, GLAY_CHANGE_TEXT})) << k.what;
      EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds) << k.what;
      EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1) << k.what;
    }
  }
  // Brought by the edit.
  for (const char * cls : {"fl", "fe", "ff"}) {
    Page p("<div id=p>X</div><div>X</div>", kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
    Node * n = element(p, "div", cls);
    insert(n, text_node(p, "XX"));
    insert(p.el("#p"), n);
    ASSERT_TRUE(equals_scratch(p, *inc, {p.el("#p"), GLAY_CHANGE_CHILDREN})) << cls;
    ASSERT_EQ(gmark_tree_remove(n), GMARK_TREE_OK);
    ASSERT_TRUE(equals_scratch(p, *inc, {p.el("#p"), GLAY_CHANGE_CHILDREN})) << cls;
  }
}

TEST(Edits, ABoxOfTheTopLayerElsewhereDoesNotMakeEverything) {
  TopLayer top{{{"d", true}}, {}, {}};
  Page p("<div id=p>X</div><dialog id=d><div id=q>X</div></dialog>", kSheet, false, false, nullptr, nullptr, &top);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  for (const char * id : {"#p", "#q"}) {
    Node * target = gmark_tree_node_first_child(p.el(id));
    ASSERT_EQ(gmark_tree_node_set_data(target, "XX XX", 5), GMARK_TREE_OK);
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    ASSERT_TRUE(equals_scratch(p, *inc, {target, GLAY_CHANGE_TEXT})) << id;
    EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds) << id;
    EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1) << id;
  }
  // The body's content holds the dialog: all is made.
  insert(p.el("body"), element(p, "div", "h"));
  const GLAY_ContextStats was = glay_context_stats(inc->c);
  ASSERT_TRUE(equals_scratch(p, *inc, {p.el("body"), GLAY_CHANGE_CHILDREN}));
  EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds + 1);
}

// Taken out of the document while the caller's list still has it, a box of the top layer goes.
TEST(Edits, ABoxOfTheTopLayerTakenOutGoes) {
  TopLayer gone{{{"d", true}}, {}, {}};
  Page q("<div id=p><dialog id=d><div>X</div></dialog></div>", kSheet, false, false, nullptr, nullptr, &gone);
  std::unique_ptr<Context> held(promised_context(q));
  ASSERT_EQ(lay(*held, viewport(300, 400, 1)).result, GLAY_OK);
  ASSERT_EQ(gmark_tree_remove(q.el("#d")), GMARK_TREE_OK);
  ASSERT_TRUE(equals_scratch(q, *held, {q.el("#p"), GLAY_CHANGE_CHILDREN}));
}

// Counters, quotes and ::before that stay inside the content an edit is in, or that it does not touch, do not make all the
// boxes: the content generated alone is the nearest that nothing crosses.
TEST(Edits, WhatIsNotReachedIsNotMadeAgain) {
  const struct {
    const char * body, * what;
  } cases[] = {{"<div class=cr></div><div id=p>X</div>", "a counter elsewhere"}, {"<ol><li>X</li></ol><div id=p>X</div>", "a list elsewhere"},
      {"<div id=p>X</div><div class=qo>X</div>", "a quote after it"}, {"<div id=p><span class=be>X</span></div>", "a ::before in it"},
      {"<div id=p><ol><li id=q>X</li></ol></div>", "a list in it"}, {"<ol><li><div id=p>X</div></li></ol>", "a list item round it"}};
  for (const auto & k : cases) {
    Page p(k.body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK) << k.what;
    Node * q = p.el("#q");
    Node * first = gmark_tree_node_first_child(q ? q : p.el("#p"));
    Node * target = is_text(first) ? first : gmark_tree_node_first_child(first);
    ASSERT_EQ(gmark_tree_node_set_data(target, "XX", 2), GMARK_TREE_OK);
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    ASSERT_TRUE(equals_scratch(p, *inc, {target, GLAY_CHANGE_TEXT})) << k.what;
    EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds) << k.what;
    EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1) << k.what;
  }
}

// A paragraph added to the body, and a restyle of inline content, make their own boxes and no other paragraph's.
TEST(Edits, AParagraphPutIntoTheBodyMakesItsOwnBoxes) {
  uint64_t boxes[2][3];
  for (int size = 0; size < 2; size++) {
    Page p(paragraphs(size ? 200 : 20) + "<ol><li id=q>X</li></ol>", kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
    Node * body = p.el("body");
    for (int step = 0; step < 3; step++) {
      const GLAY_ContextStats was = glay_context_stats(inc->c);
      GLAY_Change change{body, GLAY_CHANGE_CHILDREN};
      if (step == 0) {
        Node * n = element(p, "div", "");
        insert(n, text_node(p, "XX"));
        insert(body, n, p.el("#p"));
      }
      else if (step == 1) {
        Node * b = gmark_tree_node_next_sibling(gmark_tree_node_first_child(p.el("#p")));
        set_class(b, "p");
        change = {b, GLAY_CHANGE_STYLE};
      }
      else {
        Node * item = gmark_tree_node_first_child(p.el("#q"));
        change = {item, GLAY_CHANGE_TEXT};
        ASSERT_EQ(gmark_tree_node_set_data(item, "XXXX", 4), GMARK_TREE_OK);
      }
      ASSERT_TRUE(equals_scratch(p, *inc, change)) << step;
      const GLAY_ContextStats is = glay_context_stats(inc->c);
      EXPECT_EQ(is.box_builds, was.box_builds) << step;
      EXPECT_EQ(is.list_builds, was.list_builds + 1) << step;
      boxes[size][step] = is.boxes - was.boxes;
      std::printf("paragraphs %d step %d: %llu boxes made, %llu layouts\n", size ? 200 : 20, step,
          (unsigned long long)(is.boxes - was.boxes), (unsigned long long)(is.layouts - was.layouts));
    }
  }
  for (int step = 0; step < 3; step++) {
    EXPECT_EQ(boxes[0][step], boxes[1][step]) << step;
  }
}

// An element taken out, put back elsewhere and then edited is generated alone at its new place: nothing kept names its old
// box.
TEST(Edits, AnElementPutBackIsFoundAtItsNewPlace) {
  Page p("<div id=a><div id=x><div class=h></div></div></div><div id=b><div class=h></div></div>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  Node * a = p.el("#a"), * b = p.el("#b"), * x = p.el("#x");
  ASSERT_EQ(gmark_tree_remove(x), GMARK_TREE_OK);
  ASSERT_TRUE(equals_scratch(p, *inc, {a, GLAY_CHANGE_CHILDREN}));
  // (Before it, one whose box takes a place the removal freed, so that x's new box is not where its old one was.)
  insert(b, element(p, "div", "h"), gmark_tree_node_first_child(b));
  insert(b, x);
  ASSERT_TRUE(equals_scratch(p, *inc, {b, GLAY_CHANGE_CHILDREN}));
  const GLAY_ContextStats was = glay_context_stats(inc->c);
  insert(x, element(p, "div", "w h"));
  ASSERT_TRUE(equals_scratch(p, *inc, {x, GLAY_CHANGE_CHILDREN}));
  EXPECT_EQ(glay_context_stats(inc->c).box_builds, was.box_builds);
  EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1);
}

// A float, a positioned box, an atomic inline and an inline box that no edit is in are kept, however many there are: a
// paragraph put among them makes its own boxes and the anonymous ones.
TEST(Edits, FloatsPositionedAndInlineBoxesAreKept) {
  const char * const kinds[] = {"<div class=l>X</div>", "<div class=ab>X</div>", "<i class=ib>X</i>", "<span class=p>X <b>X</b></span>"};
  for (const char * kind : kinds) {
    uint64_t boxes[2];
    for (int size = 0; size < 2; size++) {
      std::string body = "<div id=p>X</div>";
      for (int i = 0; i < (size ? 40 : 4); i++) {
        body += kind;
      }
      Page p(body, kSheet);
      std::unique_ptr<Context> inc(promised_context(p));
      ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
      Node * n = element(p, "div", "");
      insert(n, text_node(p, "XX"));
      insert(p.el("body"), n, p.el("#p"));
      const GLAY_ContextStats was = glay_context_stats(inc->c);
      ASSERT_TRUE(equals_scratch(p, *inc, {p.el("body"), GLAY_CHANGE_CHILDREN})) << kind;
      const GLAY_ContextStats is = glay_context_stats(inc->c);
      EXPECT_EQ(is.box_builds, was.box_builds) << kind;
      boxes[size] = is.boxes - was.boxes;
    }
    EXPECT_EQ(boxes[0], boxes[1]) << kind;
  }
}

// A letter in a list item generates that item alone: its marker stays, and the items beside it. One whose marker is in its
// text, or whose content reads its number, goes further up.
TEST(Edits, ALetterInAListItemGeneratesTheItemAlone) {
  uint64_t boxes[2];
  for (int size = 0; size < 2; size++) {
    std::string body = "<ol>";
    for (int i = 0; i < (size ? 40 : 4); i++) {
      body += i == 2 ? "<li id=q>X</li>" : "<li>X</li>";
    }
    Page p(body + "</ol>", kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
    Node * first = gmark_tree_node_first_child(p.el("#q"));
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    ASSERT_EQ(gmark_tree_node_set_data(first, "XX", 2), GMARK_TREE_OK);
    ASSERT_TRUE(equals_scratch(p, *inc, {first, GLAY_CHANGE_TEXT}));
    const GLAY_ContextStats is = glay_context_stats(inc->c);
    EXPECT_EQ(is.box_builds, was.box_builds);
    EXPECT_EQ(is.list_builds, was.list_builds + 1);
    boxes[size] = is.boxes - was.boxes;
  }
  EXPECT_EQ(boxes[0], boxes[1]);
  const char * const climbs[] = {"<ol><li id=q class=is>X</li><li>X</li></ol>", "<ol><li id=q><span class=ci></span><span class=cn>X</span></li></ol>",
      "<ol><li id=q><div>X</div>X</li></ol>"};
  for (const char * body : climbs) {
    Page p(body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
    Node * q = p.el("#q");
    insert(q, text_node(p, "XXX"));
    ASSERT_TRUE(equals_scratch(p, *inc, {q, GLAY_CHANGE_CHILDREN})) << body;
  }
}

// An item appended to a list makes its own boxes: the items before it, whose numbers stay, are kept with all in them, and
// so are the other lists of a body that is generated again. An item put first of a numbered list changes every number.
TEST(Edits, AListItemPutInMakesItsOwnBoxes) {
  const char * const lists[] = {"", "lr", "ls"};
  for (const char * cls : lists) {
    for (bool first : {false, true}) {
      uint64_t boxes[2];
      for (int size = 0; size < 2; size++) {
        std::string items;
        for (int i = 0; i < (size ? 40 : 4); i++) {
          items += "<li>X</li>";
        }
        const std::string list = std::string("<ul class='") + cls + "'>" + items + "</ul>";
        Page p(list + "<ul id=u class='" + cls + "'>" + items + "</ul>" + list + "<div>X</div>", kSheet);
        std::unique_ptr<Context> inc(promised_context(p));
        ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
        Node * u = p.el("#u");
        for (int step = 0; step < 2; step++) {
          Node * li = element(p, "li", "");
          insert(li, text_node(p, "XX"));
          insert(u, li, first ? gmark_tree_node_first_child(u) : nullptr);
          const GLAY_ContextStats was = glay_context_stats(inc->c);
          ASSERT_TRUE(equals_scratch(p, *inc, {u, GLAY_CHANGE_CHILDREN})) << cls << " " << first;
          const GLAY_ContextStats is = glay_context_stats(inc->c);
          EXPECT_EQ(is.box_builds, was.box_builds) << cls << " " << first;
          boxes[size] = is.boxes - was.boxes;
        }
      }
      // (Put first, every item has a number of its own to take, and its marker is written again without new boxes.)
      EXPECT_EQ(boxes[0], boxes[1]) << cls << " " << first;
    }
  }
}

// List items without a counter of their own are numbered by one that comes into their scope: they are not kept then.
TEST(Edits, ACounterThatComesIntoScopeNumbersAKeptList) {
  Page p("<div id=w><div><div class=\"li mk\">X</div><div class=\"li mk\">X</div></div><div id=b>X</div></div>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  Node * w = p.el("#w"), * reset = element(p, "div", "ls");
  insert(w, reset, gmark_tree_node_first_child(w));
  ASSERT_TRUE(equals_scratch(p, *inc, {w, GLAY_CHANGE_CHILDREN}));
  ASSERT_EQ(gmark_tree_remove(reset), GMARK_TREE_OK);
  p.sync();
  ASSERT_TRUE(equals_scratch(p, *inc, {w, GLAY_CHANGE_CHILDREN}));
}

// A paragraph put into a body that has lists makes no item of them again, however long they are: with and without a
// `counter-reset` of their own.
TEST(Edits, ListsBesideAnEditAreKept) {
  for (const char * cls : {"", "lr", "ls", "rl"}) {
    uint64_t boxes[2];
    for (int size = 0; size < 2; size++) {
      std::string list = std::string("<ol class='") + cls + "'>";
      for (int i = 0; i < (size ? 40 : 4); i++) {
        list += "<li>X</li>";
      }
      list += "</ol>";
      Page p(list + "<div id=p>X</div>" + list, kSheet);
      std::unique_ptr<Context> inc(promised_context(p));
      ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
      Node * n = element(p, "div", "");
      insert(n, text_node(p, "XX"));
      insert(p.el("body"), n, p.el("#p"));
      const GLAY_ContextStats was = glay_context_stats(inc->c);
      ASSERT_TRUE(equals_scratch(p, *inc, {p.el("body"), GLAY_CHANGE_CHILDREN})) << cls;
      const GLAY_ContextStats is = glay_context_stats(inc->c);
      EXPECT_EQ(is.box_builds, was.box_builds) << cls;
      boxes[size] = is.boxes - was.boxes;
    }
    if (std::string(cls) != "rl") { // (a reversed counter's numbers are known at the end alone)
      EXPECT_EQ(boxes[0], boxes[1]) << cls;
    }
  }
}

// What reads a list's counter after it, or a number it was not reset from, is not left with the old one.
TEST(Edits, AListsCounterReadAfterItFollows) {
  const struct {
    const char * body, * what;
  } cases[] = {{"<ol class=lr id=u><li>X</li></ol><div class=li>X</div>", "a stray item after the list"},
      {"<div><ol class=lr id=u><li>X</li></ol><div class=li>X</div></div><div id=p></div>", "a stray item beside it"},
      {"<ol class=lr id=u><li>X</li></ol><div class=mk>X</div><div class='li mk'>X</div>", "a marker of its own after it"},
      {"<ol id=u><li>X</li></ol><ol><li>X</li></ol>", "lists with no reset"},
      {"<div class=li>X</div><ol id=u><li>X</li></ol><ol><li>X</li></ol>", "a counter before them"},
      {"<ol class=rl id=u><li>X</li></ol><ol class=rl><li>X</li></ol>", "reversed"},
      {"<ol class=lr id=u><li class=mk>X<ol class=lr><li class=mk>X</li></ol></li></ol>", "nested"}};
  for (const auto & k : cases) {
    Page p(k.body, kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK) << k.what;
    Node * u = p.el("#u"), * body = p.el("body");
    for (int step = 0; step < 4; step++) {
      Node * in = step < 2 ? u : body;
      Node * n = element(p, step < 2 ? "li" : "div", step == 3 ? "li" : "");
      insert(n, text_node(p, "XX"));
      insert(in, n, step % 2 ? gmark_tree_node_first_child(in) : nullptr);
      ASSERT_TRUE(equals_scratch(p, *inc, {in, GLAY_CHANGE_CHILDREN})) << k.what << " " << step;
    }
  }
}

// The blocks that break an inline box are kept as the inline box's parts are made again: a block put into one, or a
// letter in one of them, makes no other block's boxes.
TEST(Edits, BlocksThatBreakAnInlineBoxAreKept) {
  for (const char * cls : {"", "re", "p"}) {
    uint64_t appended[2], letter[2];
    for (int size = 0; size < 2; size++) {
      std::string body = std::string("<span id=a class='") + cls + "'>";
      for (int i = 0; i < (size ? 40 : 4); i++) {
        body += i == 1 ? "<div id=q>X <b>X</b></div>" : "<div>X <b>X</b></div>";
      }
      Page p(body + "</span>", kSheet);
      std::unique_ptr<Context> inc(promised_context(p));
      ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
      Node * a = p.el("#a"), * text = gmark_tree_node_first_child(p.el("#q"));
      GLAY_ContextStats was = glay_context_stats(inc->c);
      ASSERT_EQ(gmark_tree_node_set_data(text, "XX ", 3), GMARK_TREE_OK);
      ASSERT_TRUE(equals_scratch(p, *inc, {text, GLAY_CHANGE_TEXT})) << cls;
      GLAY_ContextStats is = glay_context_stats(inc->c);
      EXPECT_EQ(is.box_builds, was.box_builds) << cls;
      letter[size] = is.boxes - was.boxes;
      Node * n = element(p, "div", "h");
      insert(a, n);
      was = is;
      ASSERT_TRUE(equals_scratch(p, *inc, {a, GLAY_CHANGE_CHILDREN})) << cls;
      is = glay_context_stats(inc->c);
      EXPECT_EQ(is.box_builds, was.box_builds) << cls;
      appended[size] = is.boxes - was.boxes;
      // Taken out of the inline box, a block is in none; put back, it breaks it again.
      Node * q = p.el("#q");
      ASSERT_EQ(gmark_tree_remove(q), GMARK_TREE_OK);
      insert(p.el("body"), q);
      p.sync();
      const GLAY_Change moved[] = {{a, GLAY_CHANGE_CHILDREN}, {p.el("body"), GLAY_CHANGE_CHILDREN}};
      ASSERT_EQ(glay_context_changed(inc->c, moved, 2, nullptr), GLAY_OK);
      Context scratch(p, false);
      EXPECT_TRUE(lay(*inc, viewport(300, 400, 1)) == lay(scratch, viewport(300, 400, 1))) << cls;
      // A restyle of the inline box reaches every block in it.
      set_class(a, "f");
      ASSERT_TRUE(equals_scratch(p, *inc, {a, GLAY_CHANGE_STYLE})) << cls;
    }
    // (The inline box has a part before each block: those are made again, and nothing of the block.)
    EXPECT_EQ(letter[0], letter[1]) << cls;
    EXPECT_LT(appended[1] - appended[0], 36u * 3) << cls;
  }
}

// A row put into or taken out of a row group makes its own boxes: the other rows are kept with their cells.
TEST(Edits, ARowPutIntoARowGroupMakesItsOwnBoxes) {
  for (const char * group : {"tg", "th"}) {
    for (bool first : {false, true}) {
      uint64_t boxes[2];
      for (int size = 0; size < 2; size++) {
        std::string body = std::string("<div class=tb><div class='") + group + "' id=g>";
        for (int i = 0; i < (size ? 40 : 4); i++) {
          body += i == 1 ? "<div class=tr id=r><div class=td id=c rowspan=2>X</div><div class=td>XX</div></div>"
                         : "<div class=tr><div class=td>X</div><div class=td>X</div></div>";
        }
        Page p(body + "</div></div><div>X</div>", kSheet);
        std::unique_ptr<Context> inc(promised_context(p));
        ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
        Node * g = p.el("#g");
        for (const char * cls : {"tr", "td", "bl"}) { // (a row, a cell and a block that each take anonymous parts round them)
          Node * row = element(p, "div", cls);
          insert(row, text_node(p, "XXX"));
          insert(g, row, first ? gmark_tree_node_first_child(g) : nullptr);
          const GLAY_ContextStats was = glay_context_stats(inc->c);
          ASSERT_TRUE(equals_scratch(p, *inc, {g, GLAY_CHANGE_CHILDREN})) << group << " " << cls << " " << first;
          const GLAY_ContextStats is = glay_context_stats(inc->c);
          EXPECT_EQ(is.box_builds, was.box_builds) << cls;
          boxes[size] = is.boxes - was.boxes;
        }
        ASSERT_EQ(gmark_tree_remove(p.el("#r")), GMARK_TREE_OK);
        ASSERT_TRUE(equals_scratch(p, *inc, {g, GLAY_CHANGE_CHILDREN}));
      }
      EXPECT_EQ(boxes[0], boxes[1]) << group << " " << first;
    }
  }
}

// A run-in that no block followed is inline, and runs into one put after it.
TEST(Edits, AKeptRunInRunsIntoABlockPutAfterIt) {
  Page p("<div id=p><span class=ri>X</span>X</div>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  Node * d = p.el("#p");
  ASSERT_EQ(gmark_tree_remove(gmark_tree_node_last_child(d)), GMARK_TREE_OK);
  insert(d, element(p, "div", "bl h"));
  ASSERT_TRUE(equals_scratch(p, *inc, {d, GLAY_CHANGE_CHILDREN}));
}

// A block with a ::first-line that is kept where the content around it is generated again keeps the one reference to each of
// its styles on that line (a second one is a leak, which `make test-asan` reports).
TEST(Edits, AKeptFirstLineKeepsItsStylesOnce) {
  Page p("<div id=p><div class=fl>X</div><div>X</div></div>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  Node * para = p.el("#p");
  Node * more = element(p, "div", "h");
  for (int step = 0; step < 4; step++) {
    const GLAY_ContextStats was = glay_context_stats(inc->c);
    if (step % 2) {
      ASSERT_EQ(gmark_tree_remove(more), GMARK_TREE_OK);
    }
    else {
      insert(para, more);
    }
    ASSERT_TRUE(equals_scratch(p, *inc, {para, GLAY_CHANGE_CHILDREN})) << step;
    EXPECT_EQ(glay_context_stats(inc->c).list_builds, was.list_builds + 1) << step;
  }
}

// Ten thousand edits hold no more memory than ten: the boxes' places, the map's entries and the inline paragraphs of what
// went are used again.
TEST(Edits, ManyEditsHoldNoMore) {
  Page p(paragraphs(10), kSheet);
  Held held;
  std::unique_ptr<Context> inc(promised_context(p, &held.a));
  const GLAY_Environment env = viewport(300, 400, 1);
  ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
  Node * para = p.el("#p");
  Node * first = gmark_tree_node_first_child(para);
  Node * more[3] = {element(p, "div", "h"), element(p, "div", "h"), element(p, "span", "ib")};
  insert(more[2], text_node(p, "X"));
  size_t after_ten = 0;
  for (int step = 0; step < 12 * 834; step++) {
    // (A letter, then none to three elements put after it, or taken out again: the same content every twelve edits.)
    const int n = step / 3 % 4;
    GLAY_Change change{para, GLAY_CHANGE_CHILDREN};
    if (step % 3 == 0) {
      ASSERT_EQ(gmark_tree_node_set_data(first, step % 2 ? "XXX " : "X ", step % 2 ? 4 : 2), GMARK_TREE_OK);
      change = {first, GLAY_CHANGE_TEXT};
    }
    else if (step % 3 == 1) {
      if (n) {
        insert(para, more[n - 1]);
      }
    }
    else if (n == 3) {
      for (Node * m : more) {
        ASSERT_EQ(gmark_tree_remove(m), GMARK_TREE_OK);
      }
    }
    p.sync();
    ASSERT_EQ(glay_context_changed(inc->c, &change, 1, nullptr), GLAY_OK);
    inc->refused.features.clear();
    GLAY_LayoutResult * result = nullptr;
    ASSERT_EQ(glay_context_layout(inc->c, &env, &result, nullptr), GLAY_OK);
    glay_layout_result_unref(result);
    if (step == 12 * 3 - 1) {
      after_ten = held.bytes;
    }
  }
  EXPECT_EQ(glay_context_stats(inc->c).box_builds, 1u);
  EXPECT_EQ(held.bytes, after_ten);
}

// A break is no box that holds anything, though a tree can have elements in one: what is in it is not looked at, for whether the box around
// holds blocks either.
TEST(Edits, WhatIsInABreakMakesNoBox) {
  for (const char * around : {"", "bl", "rb", "kr", "ri", "fx"}) {
    for (const char * tag : {"br", "wbr"}) {
      for (const char * cls : {"", "gd", "lb", "ib"}) {
        const bool plain = !*around || std::string(around) == "bl";
        if (plain && (std::string(cls) == "gd" || std::string(cls) == "lb")) {
          continue; // (block-level there: a box like any other, and no break)
        }
        Made made[2];
        for (int with = 0; with < 2; with++) {
          Page p("", kSheet);
          Node * box = element(p, "div", around), * brk = element(p, tag, cls);
          insert(p.el("body"), box);
          insert(box, text_node(p, "XX"));
          insert(box, brk);
          insert(box, text_node(p, "X"));
          if (with) {
            for (const char * in : {"bl", "fi", "tb"}) {
              Node * n = element(p, "div", in);
              insert(n, text_node(p, "X"));
              insert(brk, n);
            }
          }
          p.sync();
          Context c(p, false);
          made[with] = lay(c, viewport(300, 400, 1));
        }
        EXPECT_EQ(made[1].result, GLAY_OK) << around << " " << tag << " " << cls << ": " << made[1].said;
        EXPECT_EQ(made[1].count, made[0].count) << around << " " << tag << " " << cls;
      }
    }
  }
}

// The control of the comparison: an edit that is not reported leaves the two apart, for each kind.
TEST(Edits, AnEditNotReportedIsSeen) {
  size_t seen[kKinds] = {};
  for (unsigned seq = 0; seq < 60; seq++) {
    std::mt19937 rng(seq + 9001);
    Page p("", kSheet);
    int left = 45;
    while (left > 0) {
      grow(rng, p, p.el("body"), int(kDepths) + 1, &left);
    }
    p.sync();
    Context inc(p, false);
    const GLAY_Environment env = viewport(300, 400, 1);
    const Made before = lay(inc, env);
    ASSERT_EQ(before.result, GLAY_OK) << before.said << "\n" << written(p.el("body"));
    Edit e{};
    std::vector<GLAY_Change> changes;
    // (What is removed stays the document's, so the context's boxes still name nodes that are there. Text is read at a generation
    // alone.)
    if (!edit(rng, p, &e, &changes)) {
      continue;
    }
    p.sync();
    Context scratch(p, false);
    inc.refused.features.clear();
    seen[e.kind] += !(lay(inc, env) == lay(scratch, env));
  }
  for (int kind = 0; kind < kKinds; kind++) {
    EXPECT_GE(seen[kind], 1u) << kKindNames[kind];
  }
}

// ---- what reaches past the parent ----

namespace {

// Whether a box outside `parent`'s is another than it was. A box is in it whose node, or that of a box round it, is `parent` or in it:
// an anonymous box, a ::first-letter's and a run-in's belong where they are.
bool others_changed(const Made & before, const Made & after, const Node * parent) {
  const auto outside = [&](const Made & m) {
    std::vector<std::pair<const void *, std::string>> out;
    std::vector<bool> in;
    for (size_t i = 0; i < m.boxes.size(); i++) {
      in.push_back((i && in[m.parents[i]]) || holds(parent, static_cast<const Node *>(m.nodes[i])));
      if (!in[i]) {
        out.emplace_back(m.nodes[i], m.boxes[i]);
      }
    }
    return out;
  };
  return outside(before) != outside(after);
}

struct Case {
  const char * what;
  const char * body;   // with the parent the edit is made in, #p
  const char * tag;    // the element inserted as the first child, or NULL: text
  const char * cls;    // its class
  const char * text;   // its text; or without `tag`, the data the first child, a text node, is given, or a new text node's
  bool reaches;        // boxes outside #p change
};

const Case kReach[] = {
    {"a block in an inline box breaks the boxes around it", "<div>X<span>X<b id=p>X</b>X</span>X</div>", "div", "", "X", true},
    {"the first block among inline content wraps it", "<div>X <i id=p class=co></i> X</div>", "div", "", "X", true},
    {"text between two cells makes them one table no more", "<div><b class=td>X</b><i id=p class=co> </i><b class=td>X</b></div>", nullptr, "", "X", true},
    {"a part of a table among inline content", "<div><i id=p class=co></i><b class=td>X</b></div>", "b", "td", "X", true},
    {"a child of display: contents is its parent's", "<div class=fx><i id=p class=co></i><b>X</b></div>", nullptr, "", "X", true},
    {"the text a ::first-letter takes", "<div class=fe><span id=p>X</span><b>XX</b></div>", nullptr, "", "", true},
    {"a counter that later text reads", "<div class=cr><div id=p></div><div class='ci cn'>X</div></div>", "div", "ci", "", true},
    {"a reversed counter that earlier text reads", "<div class=rv><div class='ci cn'>X</div><div id=p></div></div>", "div", "ci", "", true},
    {"the number of a later list item", "<ol class=is><div id=p></div><li class=is>X</li></ol>", "li", "is", "X", true},
    {"the depth of later quotes", "<div id=p></div><div class='qo qc'>X</div>", "div", "qo", "X", true},
    {"text between a run-in and the block that takes it", "<b class=ri>X</b><i id=p class=co></i><div>X</div>", nullptr, "", "X", true},
    {"a run-in before the block that takes it", "<i id=p class=co></i><div>X</div>", "b", "ri", "X", true},
    {"a marker in its scroll container's group", "<div class=gr><div id=p></div></div>", "div", "sm", "X", true},
    {"a legend through display: contents", "<fieldset><i id=p class=co></i><div>X</div></fieldset>", "legend", "", "X", true},
};

const Case kKept[] = {
    {"a first letter in the first of two blocks", "<div class=fe><div id=p></div><div>XX</div></div>", nullptr, "", "X", false},
    {"a counter whose scope ends with the block", "<div class=cr><div id=p></div><div class='ci cs'>X</div></div>", "div", "cr", "", false},
    {"text in a block", "<div id=p>X</div><div>X</div>", nullptr, "", "XX XX", false},
    {"text between a list item's marker and its end", "<ol class=is><li id=p class=is>X</li><li class=is>X</li></ol>", nullptr, "", "XX", false},
    {"an inline box in a block", "<div>X</div><div id=p>X</div>", "b", "", "X", false},
    {"a block among a block's text", "<div id=p>X</div><div>X</div>", "div", "", "X", false},
    {"a block in an inline block", "<div>X<b class=ib id=p>X</b>X</div>", "div", "", "X", false},
    {"a child in a cell", "<table><tr><td id=p>X<td>X</table>", "div", "", "X", false},
    {"a float in a block", "<div id=p>X</div><div>XX XX</div>", "div", "l", "X", false},
    {"a positioned box in a block", "<div id=p>X</div><div>X</div>", "div", "ab", "X", false},
    {"a child of a flex item", "<div class=fx><div id=p>X</div><b>X</b></div>", "div", "", "X", false},
    {"a counter in style containment", "<div class=cr><div id=p class=st></div><div class='ci cn'>X</div></div>", "div", "ci", "", false},
    {"text in a block after a ::first-letter's", "<div class=fe><div>X</div><div id=p>X</div></div>", nullptr, "", "XX", false},
};

void check_case(const Case & k) {
  Page p(k.body, kSheet);
  RecycledContext inc(p, false);
  const GLAY_Environment env = viewport(300, 400, 1);
  const Made before = lay(inc, env);
  Node * parent = p.el("#p"), * first = gmark_tree_node_first_child(parent);
  GLAY_Change change{parent, GLAY_CHANGE_CHILDREN};
  ASSERT_EQ(before.result, GLAY_OK) << k.what << ": " << before.said;
  if (k.tag) {
    Node * n = element(p, k.tag, k.cls);
    if (*k.text) {
      insert(n, text_node(p, k.text));
    }
    insert(parent, n, first);
  }
  else if (first) {
    ASSERT_TRUE(is_text(first)) << k.what;
    ASSERT_EQ(gmark_tree_node_set_data(first, k.text, std::strlen(k.text)), GMARK_TREE_OK);
    change = {first, GLAY_CHANGE_TEXT};
  }
  else {
    insert(parent, text_node(p, k.text));
  }
  p.sync();
  ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
  inc.refused.features.clear();
  const Made got = lay(inc, env);
  Context scratch(p, false);
  const Made want = lay(scratch, env);
  EXPECT_TRUE(got == want) << k.what << ": " << apart(got, want);
  EXPECT_FALSE(got == before) << k.what;
  EXPECT_EQ(others_changed(before, got, parent), k.reaches) << k.what << ": " << apart(before, got);
}

} // namespace

TEST(Edits, WhatReachesPastTheParent) {
  for (const Case & k : kReach) {
    check_case(k);
  }
}

TEST(Edits, WhatStaysInTheParent) {
  for (const Case & k : kKept) {
    check_case(k);
  }
}

// A restyle that would keep the box, but for a counter that text after it reads.
TEST(Edits, ARestyleOfACounterReachesLaterText) {
  Page p("<div class=cr><div id=p><div class=h></div></div><div class=cn>X</div></div>", kSheet);
  RecycledContext inc(p, false);
  const GLAY_Environment env = viewport(300, 400, 1);
  Made last = lay(inc, env);
  ASSERT_EQ(last.result, GLAY_OK) << last.said;
  Node * n = p.el("#p");
  for (const char * cls : {"ci", "w"}) {
    set_class(n, cls);
    p.sync();
    const GLAY_Change change{n, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
    const Made got = lay(inc, env);
    Context scratch(p, false);
    const Made want = lay(scratch, env);
    EXPECT_TRUE(got == want) << cls << ": " << apart(got, want);
    EXPECT_TRUE(others_changed(last, got, n)) << cls;
    last = got;
  }
}

// A fragment box's style is the one its element has in a box of its number, and the check of the promise compares that one.
TEST(Edits, AFragmentBoxIsNoUnreportedRestyle) {
  Page p("<div id=p>X</div><div>X</div>", "html{font:10px/10px Ahem;continue:fragments;height:15px}");
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  Node * text = gmark_tree_node_first_child(p.el("#p"));
  ASSERT_EQ(gmark_tree_node_set_data(text, "XX", 2), GMARK_TREE_OK);
  EXPECT_TRUE(equals_scratch(p, *inc, {text, GLAY_CHANGE_TEXT}));
}

// The box of a `display: contents` element goes round the anonymous ruby made in it, though both hold the same text.
TEST(Edits, ARubyInDisplayContentsIsInItsBox) {
  Page p("<span><span class='co pr'><span class=rt></span></span></span>", kSheet);
  Context c(p, false);
  const Made m = lay(c, viewport(300, 400, 1));
  EXPECT_EQ(m.result, GLAY_OK) << m.said;
}

// A float between a clamp's ellipsis and the forced break the ellipsis takes in is at a place in the text.
TEST(Edits, AFloatBeforeTheBreakAfterAnEllipsisIsPlaced) {
  Page p("<div class='lc pr'>X<div><span><div class=r></div>\n</span></div>X</div>", kSheet);
  Context c(p, false);
  const Made m = lay(c, viewport(300, 400, 1));
  EXPECT_EQ(m.result, GLAY_OK) << m.said;
}

// A box whose content began to count after it was made is not kept as it is where what comes before it counts otherwise.
TEST(Edits, ContentThatCameToCountIsCountedAgain) {
  Page p("<div id=d><div id=p></div></div><div class=cr><div class='ci cn'>X</div></div>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, viewport(300, 400, 1)).result, GLAY_OK);
  Node * inner = p.el("#p");
  Node * counts = element(p, "div", "ci cn");
  insert(counts, text_node(p, "X"));
  insert(inner, counts);
  ASSERT_TRUE(equals_scratch(p, *inc, {inner, GLAY_CHANGE_CHILDREN}));
  Node * body = p.el("body");
  ASSERT_EQ(gmark_tree_insert_before(body, element(p, "div", "cr"), p.el("#d")), GMARK_TREE_OK);
  EXPECT_TRUE(equals_scratch(p, *inc, {body, GLAY_CHANGE_CHILDREN}));
}

// A paragraph of no height beside a float keeps beside it: a change of the float's size moves what is in the paragraph, which is
// elsewhere in the tree from all that changed.
TEST(Edits, AParagraphOfNoHeightFollowsTheFloatItIsBeside) {
  Page p("<div class=l id=f></div><div><span></span></div>", kSheet);
  RecycledContext inc(p, false);
  const GLAY_Environment env = viewport(300, 400, 1);
  ASSERT_EQ(lay(inc, env).result, GLAY_OK);
  Node * n = p.el("#f");
  for (const char * cls : {"l w h", "l", "l w h"}) {
    set_class(n, cls);
    p.sync();
    const GLAY_Change change{n, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
    const Made got = lay(inc, env);
    Context scratch(p, false);
    const Made want = lay(scratch, env);
    EXPECT_TRUE(got == want) << cls << ": " << apart(got, want);
  }
}


// The elements and text of `source` added to `at` as they are written, whatever HTML's parser would make of them.
void fill(Page & p, Node * at, const std::string & source) {
  for (size_t i = 0; i < source.size();) {
    if (source[i] != '<') {
      size_t end = source.find('<', i);
      end = end == std::string::npos ? source.size() : end;
      insert(at, text_node(p, source.substr(i, end - i)));
      i = end;
      continue;
    }
    const size_t end = source.find('>', i);
    const std::string tag = source.substr(i + 1, end - i - 1);
    i = end + 1;
    if (tag[0] == '/') {
      at = gmark_tree_node_parent(at);
      continue;
    }
    std::string classes;
    const size_t from = tag.find("class=");
    if (from != std::string::npos) {
      classes = tag.substr(from + 6);
      classes = classes[0] == '\'' ? classes.substr(1, classes.size() - 2) : classes;
    }
    Node * n = element(p, tag.substr(0, tag.find(' ')).c_str(), classes);
    insert(at, n);
    at = n;
  }
  p.sync();
}

// Documents a fresh layout failed on: a table that begins past the end of its column, in a cell after a line, and a ruby
// whose first base has nothing in it before one whose content has a box of its own.
TEST(Edits, DocumentsAFreshLayoutOnceRefused) {
  for (const char * body : {"<div class=f><div class=mc>X<div class=l><div class=rt>XX XX</div></div><span class=li></span>"
                            "<div class=tr>'<div class=tg><div class=li></div></div></div></div></div>",
           "<ruby><span></span><div class=ba></div><div></div></ruby>"}) {
    Page p(body, kSheet);
    Context cx(p, false);
    const Made made = lay(cx, viewport(300, 400, 1));
    EXPECT_EQ(made.result, GLAY_OK) << made.said << "\n" << body;
  }
}

// Documents whose layout in pages once failed: a cell that nothing precedes was pushed on, a break was made before
// an empty line after the one that holds the end of the text, and a float after a line with a forced break in it was laid
// out in two ways by turns, without end.
TEST(Edits, DocumentsALayoutInPagesOnceRefused) {
  g_paged = true;
  for (const char * body : {"<div class=mc><table><div></div><div class=bb></div></table></div>",
           "<table><p class=mc><td><div class=rt></div><div></div>'</td>X<tbody><div></div></tbody><td class='r mc'><td></td></td></p></table>",
           "<table><div class=mc><tbody><span class=gd><table></table><object><tr class=bb></tr></object></span></tbody></div></table>",
           "<table class=rt></table><div class=f><span class=rt></span><p class=w>XX X</p></div><tr class='r mc'><br></br><span class=p></span></tr>",
           "<div class=bfc>X<p class='r h'>X<div class=bb></div></p></div>"}) {
    Page p("", kSheet);
    fill(p, p.el("body"), body);
    Context cx(p, false);
    const Made made = lay(cx, viewport(300, 400, 1));
    EXPECT_EQ(made.result, GLAY_OK) << made.said << "\n" << body;
  }
  g_paged = false;
}

// A run-in waiting for a block box leaves those met on the way to it, and in it, to wait for theirs: in a box that is
// no sibling of what it waits for, a sequence of its own; in the box it waits for, the same one.
TEST(Edits, RunInsWaitingAtOnceEachReachTheirBox) {
  const struct {
    const char * body, * text;
  } cases[] = {{"<b class=ri>R </b><div><b class=ri>S </b><div>X</div></div>", "R S X"},
      {"<b class=ri>R </b> <div> <b class=ri>S </b> <div>X</div></div>", "R S X"},
      {"<b class=ri>R </b><div><div class=rq><div>X</div></div></div>", "R R X"},
      {"<b class=ri>R </b><div class=ab><b class=ri>S </b><div>X</div></div><div>Y</div>", "S XR Y"},
      {"<b class=ri>R </b><div class=ab><div class=rq><div>X</div></div></div><div>Y</div>", "R XR Y"},
      {"<b class=ri>R </b><div class=l><b class=ri>S </b></div><div>Y</div>", "S R Y"}};
  for (const auto & k : cases) {
    Page p(k.body, kSheet);
    Context cx(p, false);
    const Made made = lay(cx, viewport(300, 400, 1));
    ASSERT_EQ(made.result, GLAY_OK) << made.said << "\n" << k.body;
    std::string text;
    for (const std::string & box : made.boxes) {
      const size_t from = box.find('"');
      if (from != std::string::npos) {
        text += box.substr(from + 1, box.rfind('"') - from - 1);
      }
    }
    EXPECT_EQ(text, k.text) << k.body;
  }
}

// An element's run-in ::before is in a box of a child's: a restyle of the element that takes it away reaches there.
TEST(Edits, ARunInBeforeThatARestyleTakesAwayLeavesTheChild) {
  for (bool promised : {false, true}) {
    for (const char * body : {"<div id=p class=rq><div>X</div></div>", "<div id=p class=rq><div><div>X</div></div></div>"}) {
      Page p(body, kSheet);
      RecycledContext inc(p, false, GLAY_DOCUMENT_NO_QUIRKS, promised);
      const GLAY_Environment env = viewport(300, 400, 1);
      ASSERT_EQ(lay(inc, env).result, GLAY_OK) << body;
      Node * at = p.el("#p");
      set_class(at, "w");
      p.sync();
      const GLAY_Change change{at, GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
      const Made got = lay(inc, env);
      Context scratch(p, false);
      const Made want = lay(scratch, env);
      ASSERT_TRUE(got == want) << body << "\n" << apart(got, want);
    }
  }
}

// What a box that could be kept depends on beyond itself: a reversed() counter's starting value counts what the following
// siblings of its element do to it, and a fieldset whose display is a part of a table is a block or an atomic inline by
// where it is, with one style.
TEST(Edits, BoxesThatDependOnWhatIsAroundThemAreMadeAgain) {
  const GLAY_Environment env = viewport(300, 400, 1);
  {
    Page p("<div class=rl><div class=is><li></li></div></div><div id=a class=li></div>", kSheet);
    std::unique_ptr<Context> inc(promised_context(p));
    ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
    Node * a = p.el("#a");
    set_class(a, "ib");
    ASSERT_TRUE(equals_scratch(p, *inc, {a, GLAY_CHANGE_STYLE}));
  }
  Page p("<rt id=r></rt><div id=d><fieldset id=f class=tc></fieldset></div>", kSheet);
  std::unique_ptr<Context> inc(promised_context(p));
  ASSERT_EQ(lay(*inc, env).result, GLAY_OK);
  Node * body = p.el("body"), * r = p.el("#r"), * d = p.el("#d"), * f = p.el("#f");
  for (Node * to : {r, d, body, r, body}) {
    Node * from = gmark_tree_node_parent(f);
    ASSERT_EQ(gmark_tree_remove(f), GMARK_TREE_OK);
    insert(to, f);
    const GLAY_Change also{to, GLAY_CHANGE_CHILDREN};
    ASSERT_TRUE(equals_scratch(p, *inc, {from, GLAY_CHANGE_CHILDREN}, &also));
  }
}

// A cross-reference that leads nowhere is kept track of as one that leads somewhere is: the id it names may come.
TEST(Edits, AReferenceThatLedNowhereFindsItsTarget) {
  for (bool promised : {false, true}) {
    for (bool inserted : {false, true}) {
      Page p("<div class=tx></div><div id=p><div id=q><div>XX</div></div></div>", kSheet);
      RecycledContext inc(p, false, GLAY_DOCUMENT_NO_QUIRKS, promised);
      const GLAY_Environment env = viewport(300, 400, 1);
      ASSERT_EQ(lay(inc, env).result, GLAY_OK);
      Node * at = p.el(inserted ? "#p" : "#q");
      GLAY_Change change{at, inserted ? GLAY_CHANGE_CHILDREN : GLAY_CHANGE_STYLE};
      Node * target = inserted ? element(p, "div", "") : at;
      ASSERT_EQ(gmark_tree_element_set_attribute(target, nullptr, nullptr, "id", "t", 1), GMARK_TREE_OK);
      if (inserted) {
        insert(target, text_node(p, "XXXX"));
        insert(at, target);
      }
      p.sync();
      ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
      const Made got = lay(inc, env);
      Context scratch(p, false);
      const Made want = lay(scratch, env);
      ASSERT_TRUE(got == want) << promised << inserted << "\n" << apart(got, want);
    }
  }
}

// A restyle that changes nothing, of an element beside what breaks or what a named flow is shown in: the ancestors are laid out
// again, and must not take from the boxes beside the element what they made for another place (a break forced by a row or an
// item, which is not one where nothing precedes it; a result made in a region that has no end, or in a page).
TEST(Edits, ARestyleBesideABreakOrAFlowKeepsNoResultOfAnotherPlace) {
  const struct {
    bool paged;
    const char * body, * restyled;
  } cases[] = {
      // (A scroll container breaks in a page and not in a table's cell measured outside one: what balanced columns made
      // of it in the page is not what they make of it for the measure.)
      {true, "<tbody><div><div class='w'></div></div><div class=mc><div class=sc></div><tbody class=bb></tbody></div></tbody>", "div.w"},
      {true, "X<table class=gd><td class=bb></td></table><div></div>", "body > div"},
      {true, "<br></br><div></div><span class=l><td class=fx><div class=bb></div></td></span>", "body > div"},
      {false, "<div class=into>X</div><ul><li class=into><ul class=h>XX XX XX XX XX XX</ul></li></ul><div class=from></div>", "body > ul"},
      {false, "<div class=into>X</div><div class=from></div><ul class=into><div><p class=h><span><tbody><div class='w h'></div>"
              "<td class='f in'></td></tbody></span></p></div></ul>", "ul > div"},
  };
  for (const auto & c : cases) {
    g_paged = c.paged;
    Page p("", kSheet);
    fill(p, p.el("body"), c.body);
    p.sync();
    RecycledContext inc(p, false);
    const GLAY_Environment env = viewport(300, 400, 1);
    ASSERT_EQ(lay(inc, env).result, GLAY_OK);
    const GLAY_Change change{p.el(c.restyled), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
    const Made got = lay(inc, env);
    Context scratch(p, false);
    const Made want = lay(scratch, env);
    EXPECT_TRUE(got == want) << c.body << "\n" << apart(got, want);
  }
  g_paged = false;
}

// The paint list of a document with so many boxes that the list of them is moved while a box's entries are put in it. (The
// allocator of a RecycledContext overwrites what is freed, so that a read of the old list shows.)
TEST(Edits, ThePaintListReadsNoBoxThatHasMoved) {
  Page p("", kSheet);
  fill(p, p.el("body"),
      R"(<div class='from'></div><div><span> <tbody>X<b><ul><tbody class='ib'><div><table class='bl'></table><tr></tr><b class='re tb'><div>X</div><tr></tr></b></div></tbody></ul>X</b></tbody></span><span><tbody class='into re'><div class='fx'><span class='ab'><b><div class='fx'><br></br>'</div>X</b></span>X</div></tbody><span><div><div></div></div>X<br></br><div><br class='ab'></br><div class='re li'></div><td></td></div>X</span><p>'</p></span></div><div class='in'><div><div class='tb'><div><div></div></div>X<span class='bl'><b></b><b></b></span><br></br></div><object></object></div></div><div class='into'>X</div><div class='td'><li class=' from'></li></div>)");
  p.sync();
  RecycledContext recycled_memory(p, false);
  Context fresh(p, false);
  const GLAY_Environment env = viewport(300, 400, 1);
  const Made got = lay(recycled_memory, env), want = lay(fresh, env);
  ASSERT_EQ(want.result, GLAY_OK) << want.said;
  EXPECT_TRUE(got == want) << apart(got, want);
}

// A line that sticks out of a box of a set height, in columns: a result for the box that was made where the line had room is not
// one for a place where only the box has it.
TEST(Edits, ALineThatSticksOutOfItsBoxNeedsItsRoomInAResultUsedAgain) {
  Page p("", kSheet);
  fill(p, p.el("body"), "<b class='mc bl'><td><tbody class=fd> XXXX </tbody></td><ul class=h>'</ul></b>");
  p.sync();
  RecycledContext inc(p, false, GLAY_DOCUMENT_NO_QUIRKS, true);
  const GLAY_Environment env = viewport(300, 400, 1);
  ASSERT_EQ(lay(inc, env).result, GLAY_OK);
  Node * body = p.el(".fd");
  Versions styles;
  versions(p, p.el("body"), &styles);
  std::vector<GLAY_Change> changes{{body, GLAY_CHANGE_CHILDREN}};
  ASSERT_EQ(gmark_tree_remove(gmark_tree_node_first_child(body)), GMARK_TREE_OK);
  p.sync();
  report_moved(p, styles, &changes);
  ASSERT_EQ(glay_context_changed(inc.c, changes.data(), changes.size(), nullptr), GLAY_OK);
  const Made got = lay(inc, env);
  Context scratch(p, false);
  const Made want = lay(scratch, env);
  EXPECT_TRUE(got == want) << apart(got, want);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
