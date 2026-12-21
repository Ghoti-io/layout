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
 * Embellished operators, space-like boxes, and the form and properties of operators (src/math/embellish.c). Each test
 * quotes the sentence of MathML Core that it holds the code to.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include "../../src/math/embellish_internal.h"
}

namespace {

struct Node {
  std::string name;
  GLAY_MathBoxKind kind = GLAY_MATH_BOX_OTHER;
  bool in_flow = true;
  bool no_record = false; /* "!": the caller keeps no answer for it */
  std::map<std::string, std::string> attributes;
  std::string text;
  bool not_only_text = false;
  int em = 18; /* px, so that the dictionary's spacing is a whole number of px */
  Node * parent = nullptr;
  Node * next = nullptr;
  std::vector<Node *> children;
  GLAY_MathEmbellishment record;
};

const char * const FORMS[] = {"infix", "prefix", "postfix"};

/* A tree written as `name{attribute=value;...}"text"(children)`, with "~" before a box that is out of flow and "!" before one
   with no record. `anon` is an anonymous mrow box and `html` an HTML element. */
class Tree {
public:
  Node * root = nullptr;
  size_t calls = 0;
  uintptr_t low = UINTPTR_MAX, high = 0;
  std::multiset<const Node *> reported;

  explicit Tree(const std::string & written) {
    root = parse(written);
    embellish();
  }
  Tree() {}

  Node * add(const std::string & name) {
    all.emplace_back(new Node);
    Node * n = all.back().get();
    n->name = name;
    n->kind = name == "html" ? GLAY_MATH_BOX_OTHER : glay__math_box_kind(name.data(), name.size());
    /* What an answer holds before it is found must not matter. */
    n->record.core = &rubbish;
    n->record.placed = GLAY_MATH_FORM_POSTFIX;
    n->record.space_like = true;
    return n;
  }

  Node * parse(const std::string & written) {
    s = written;
    at = 0;
    Node * n = node();
    EXPECT_EQ(at, s.size()) << written;
    return n;
  }

  static void link(Node * n) {
    for (size_t i = 0; i < n->children.size(); ++i) {
      n->children[i]->parent = n;
      n->children[i]->next = i + 1 < n->children.size() ? n->children[i + 1] : nullptr;
    }
  }

  GLAY_MathTree callbacks() {
    GLAY_MathTree t;
    t.user = this;
    t.parent = [](void * u, const void * b) -> const void * { return seen(u), node_of(b)->parent; };
    t.first_child = [](void * u, const void * b) -> const void * {
      seen(u);
      return node_of(b)->children.empty() ? nullptr : node_of(b)->children[0];
    };
    t.next_sibling = [](void * u, const void * b) -> const void * { return seen(u), node_of(b)->next; };
    t.in_flow = [](void * u, const void * b) { return seen(u), node_of(b)->in_flow; };
    t.kind = [](void * u, const void * b) {
      EXPECT_FALSE(node_of(b)->no_record);
      return seen(u), node_of(b)->kind;
    };
    t.record = [](void * u, const void * b) {
      seen(u);
      return node_of(b)->no_record ? nullptr : &const_cast<Node *>(node_of(b))->record;
    };
    t.changed = [](void * u, const void * b) { static_cast<Tree *>(u)->reported.insert(node_of(b)); };
    return t;
  }

  void embellish() { embellish(root); }
  void embellish(Node * n) {
    GLAY_MathTree t = callbacks();
    glay__math_embellish(&t, n);
  }
  void update(Node * n) {
    GLAY_MathTree t = callbacks();
    reported.clear();
    glay__math_embellish_update(&t, root, n);
  }

  /* The first box of this name in document order. */
  Node * find(const std::string & name) { return find(root, name); }

  /* The boxes in document order: "_" after one that is space-like, and after an embellished operator its core's text and its
     place's form. */
  std::string show() {
    std::string out;
    show(root, out);
    return out;
  }

private:
  std::vector<std::unique_ptr<Node>> all;
  std::string s;
  size_t at = 0;
  int rubbish = 0;

  static const Node * node_of(const void * b) { return static_cast<const Node *>(b); }

  static void seen(void * u) {
    Tree * t = static_cast<Tree *>(u);
    ++t->calls;
    uintptr_t frame = (uintptr_t)__builtin_frame_address(0);
    t->low = std::min(t->low, frame);
    t->high = std::max(t->high, frame);
  }

  std::string until(const std::string & ends) {
    size_t from = at;
    while (at < s.size() && ends.find(s[at]) == std::string::npos) {
      ++at;
    }
    return s.substr(from, at - from);
  }

  Node * node() {
    bool out = s[at] == '~';
    at += out;
    bool bare = s[at] == '!';
    at += bare;
    Node * n = add(until(" (){}\""));
    n->in_flow = !out;
    n->no_record = bare;
    if (at < s.size() && s[at] == '{') {
      while (s[at] != '}') {
        ++at;
        std::string key = until("=");
        ++at;
        n->attributes[key] = until(";}");
      }
      ++at;
    }
    if (at < s.size() && s[at] == '"') {
      ++at;
      n->text = until("\"");
      ++at;
    }
    if (at < s.size() && s[at] == '(') {
      while (s[at] != ')') {
        ++at;
        n->children.push_back(node());
      }
      ++at;
    }
    link(n);
    return n;
  }

  static Node * find(Node * n, const std::string & name) {
    if (n->name == name) {
      return n;
    }
    for (Node * c : n->children) {
      if (Node * hit = find(c, name)) {
        return hit;
      }
    }
    return nullptr;
  }

  static void show(const Node * n, std::string & out) {
    out += (out.empty() ? "" : " ") + n->name;
    if (!n->no_record) {
      out += n->record.space_like ? "_" : "";
      if (n->record.core != nullptr) {
        out += "<" + node_of(n->record.core)->text + " " + FORMS[n->record.placed] + ">";
      }
    }
    for (const Node * c : n->children) {
      show(c, out);
    }
  }
};

std::string shown(const std::string & written) { return Tree(written).show(); }

/* ---- the elements ---- */

TEST(MathBoxKind, FollowsTheTextsListsOfElements) {
  const std::map<std::string, GLAY_MathBoxKind> want = {
      /* "The grouping elements are a, maction, math, merror, mphantom, mprescripts, mrow, mstyle, semantics and unknown
         MathML elements." */
      {"a", GLAY_MATH_BOX_GROUP}, {"maction", GLAY_MATH_BOX_GROUP}, {"math", GLAY_MATH_BOX_GROUP},
      {"merror", GLAY_MATH_BOX_GROUP}, {"mphantom", GLAY_MATH_BOX_GROUP}, {"mprescripts", GLAY_MATH_BOX_GROUP},
      {"mrow", GLAY_MATH_BOX_GROUP}, {"mstyle", GLAY_MATH_BOX_GROUP}, {"semantics", GLAY_MATH_BOX_GROUP},
      {"menclose", GLAY_MATH_BOX_GROUP}, {"mo2", GLAY_MATH_BOX_GROUP}, {"MO", GLAY_MATH_BOX_GROUP}, {"m", GLAY_MATH_BOX_GROUP},
      /* Under the same rules everywhere: "a grouping element or mpadded". */
      {"mpadded", GLAY_MATH_BOX_GROUP},
      /* "The scripted elements are mmultiscripts, mover, msub, msubsup, msup, munder and munderover." */
      {"mmultiscripts", GLAY_MATH_BOX_SCRIPTED}, {"mover", GLAY_MATH_BOX_SCRIPTED}, {"msub", GLAY_MATH_BOX_SCRIPTED},
      {"msubsup", GLAY_MATH_BOX_SCRIPTED}, {"msup", GLAY_MATH_BOX_SCRIPTED}, {"munder", GLAY_MATH_BOX_SCRIPTED},
      {"munderover", GLAY_MATH_BOX_SCRIPTED},
      {"mo", GLAY_MATH_BOX_OPERATOR}, {"mfrac", GLAY_MATH_BOX_FRACTION}, {"msqrt", GLAY_MATH_BOX_SQRT},
      {"mtext", GLAY_MATH_BOX_SPACE}, {"mspace", GLAY_MATH_BOX_SPACE},
      /* The rest of the text's list of elements, which no definition names. */
      {"annotation", GLAY_MATH_BOX_OTHER}, {"annotation-xml", GLAY_MATH_BOX_OTHER}, {"mi", GLAY_MATH_BOX_OTHER},
      {"mn", GLAY_MATH_BOX_OTHER}, {"mroot", GLAY_MATH_BOX_OTHER}, {"ms", GLAY_MATH_BOX_OTHER},
      {"mtable", GLAY_MATH_BOX_OTHER}, {"mtd", GLAY_MATH_BOX_OTHER}, {"mtr", GLAY_MATH_BOX_OTHER},
  };
  for (const auto & [name, kind] : want) {
    std::unique_ptr<char[]> exact(new char[name.size()]);
    std::copy(name.begin(), name.end(), exact.get());
    EXPECT_EQ(glay__math_box_kind(exact.get(), name.size()), kind) << name;
  }
}

/* ---- space-like ---- */

TEST(MathSpaceLike, AnMtextOrAnMspaceIs) {
  /* "an mtext or mspace" */
  EXPECT_EQ(shown("mtext"), "mtext_");
  EXPECT_EQ(shown("mspace"), "mspace_");
  EXPECT_EQ(shown("ms"), "ms");
  /* Whatever an mtext has in it. */
  EXPECT_EQ(shown("mtext(html)"), "mtext_ html");
}

TEST(MathSpaceLike, AGroupIsWhoseEveryInFlowChildIs) {
  /* "or a grouping element or mpadded all of whose in-flow children are space-like" */
  EXPECT_EQ(shown("mrow(mtext mspace)"), "mrow_ mtext_ mspace_");
  EXPECT_EQ(shown("mpadded(mrow(mspace))"), "mpadded_ mrow_ mspace_");
  EXPECT_EQ(shown("mrow(mtext mi)"), "mrow mtext_ mi");
  EXPECT_EQ(shown("mrow(mi mtext)"), "mrow mi mtext_");
  EXPECT_EQ(shown("mrow(mtext ~mi)"), "mrow_ mtext_ mi");
  EXPECT_EQ(shown("menclose(mspace)"), "menclose_ mspace_");
  /* All of no children are. */
  EXPECT_EQ(shown("mrow"), "mrow_");
  EXPECT_EQ(shown("mrow(~mi)"), "mrow_ mi");
}

TEST(MathSpaceLike, AnMphantomIsAsItsContentIs) {
  /* "Note that an mphantom is not automatically defined to be space-like, unless its content is space-like." */
  EXPECT_EQ(shown("mphantom(mi)"), "mphantom mi");
  EXPECT_EQ(shown("mphantom(mspace)"), "mphantom_ mspace_");
}

TEST(MathSpaceLike, NothingElseIsWhateverIsInIt) {
  EXPECT_EQ(shown("msub(mtext mtext)"), "msub mtext_ mtext_");
  EXPECT_EQ(shown("mfrac(mtext mtext)"), "mfrac mtext_ mtext_");
  EXPECT_EQ(shown("msqrt(mspace)"), "msqrt mspace_");
  EXPECT_EQ(shown("mroot(mspace mspace)"), "mroot mspace_ mspace_");
  EXPECT_EQ(shown("html(mspace)"), "html mspace_");
}

/* ---- embellished operators and their core ---- */

TEST(MathEmbellished, AnMoIsAndIsItsOwnCore) {
  /* "An mo element"; "The core operator of an mo element; is the element itself." */
  Tree t("mo\"+\"");
  EXPECT_EQ(t.root->record.core, t.root);
  EXPECT_EQ(t.show(), "mo<+ infix>");
  /* Whatever is in it. */
  Tree u("mo(html mo\"x\")");
  EXPECT_EQ(u.root->record.core, u.root);
}

TEST(MathEmbellished, ScriptsAndFractionsAreByTheirFirstInFlowChild) {
  /* "a scripted element or an mfrac, whose first in-flow child exists and is an embellished operator" */
  for (const char * name : {"msub", "msup", "msubsup", "munder", "mover", "munderover", "mmultiscripts", "mfrac"}) {
    std::string n = name;
    Tree t(n + "(mo\"+\" mi)");
    EXPECT_EQ(t.root->record.core, t.find("mo")) << n;
    EXPECT_EQ(Tree(n + "(mi mo\"+\")").root->record.core, nullptr) << n;
    EXPECT_EQ(Tree(n).root->record.core, nullptr) << n;
    EXPECT_EQ(Tree(n + "(~mo\"+\")").root->record.core, nullptr) << n;
    EXPECT_EQ(Tree(n + "(~mi mo\"+\" mi)").root->record.core != nullptr, true) << n;
    /* A space-like child is a child like another here. */
    EXPECT_EQ(Tree(n + "(mspace mo\"+\")").root->record.core, nullptr) << n;
  }
}

TEST(MathEmbellished, AGroupIsByItsOneEmbellishedChildBesideSpace) {
  /* "a grouping element or mpadded, whose in-flow children consist (in any order) of one embellished operator and zero or
     more space-like elements" */
  EXPECT_EQ(shown("mrow(mo\"+\")"), "mrow<+ infix> mo<+ infix>");
  EXPECT_EQ(shown("mpadded(mspace mo\"+\" mtext)"), "mpadded<+ infix> mspace_ mo<+ infix> mtext_");
  EXPECT_EQ(shown("mstyle(mo\"+\" mspace)"), "mstyle<+ infix> mo<+ infix> mspace_");
  EXPECT_EQ(shown("mrow(mspace mo\"+\")"), "mrow<+ infix> mspace_ mo<+ infix>");
  EXPECT_EQ(shown("mrow(mo\"+\" ~mi)"), "mrow<+ infix> mo<+ infix> mi");
  EXPECT_EQ(shown("mrow(mi mo\"+\")"), "mrow mi mo<+ postfix>");
  EXPECT_EQ(shown("mrow(mo\"+\" mi)"), "mrow mo<+ prefix> mi");
  EXPECT_EQ(shown("mrow(mo\"+\" mo\"-\")"), "mrow mo<+ prefix> mo<- postfix>");
  EXPECT_EQ(shown("mrow(mo\"+\" html)"), "mrow mo<+ prefix> html");
}

TEST(MathEmbellished, NothingElseIsWhateverIsInIt) {
  EXPECT_EQ(shown("msqrt(mo\"+\")"), "msqrt mo<+ infix>");
  EXPECT_EQ(shown("mroot(mo\"+\" mo\"-\")"), "mroot mo<+ infix> mo<- infix>");
  EXPECT_EQ(shown("mtd(mo\"+\")"), "mtd mo<+ infix>");
  EXPECT_EQ(shown("mtext(mo\"+\")"), "mtext_ mo<+ infix>");
}

TEST(MathEmbellished, TheCoreIsFoundThroughEveryLevel) {
  /* "The core operator of an embellished grouping element or mpadded is the core operator of its unique embellished operator
     in-flow child." */
  Tree t("mrow(mspace mover(mpadded(munder(mfrac(mo\"=\" mo\"a\") mo\"b\")) mo\"c\"))");
  for (const char * name : {"mrow", "mover", "mpadded", "munder", "mfrac", "mo"}) {
    EXPECT_EQ(t.find(name)->record.core, t.find("mo")) << name;
  }
}

TEST(MathEmbellished, AnAnonymousMrowBoxIsAGroup) {
  /* "The same definitions apply for boxes in the visual formatting model where an anonymous <mrow> box is treated as a
     grouping element." The example of that section: "the <msqrt> element adds proper spacing around its <mo>+</mo> child while
     the <mtd> element stretches its <mo> children vertically". */
  EXPECT_EQ(shown("msqrt(anon(mi mo\"+\" mn))"), "msqrt anon mi mo<+ infix> mn");
  EXPECT_EQ(shown("mtd(anon(mo\"(\" mi mo\")\"))"), "mtd anon mo<( prefix> mi mo<) postfix>");
  EXPECT_EQ(shown("mtd(anon(mo\"+\"))"), "mtd anon<+ infix> mo<+ infix>");
}

TEST(MathEmbellished, ABoxWithNoRecordCountsAndIsNotEntered) {
  EXPECT_EQ(shown("mrow(mo\"(\" !html)"), "mrow mo<( prefix> html");
  EXPECT_EQ(shown("mrow(mo\"(\" ~!html)"), "mrow<( infix> mo<( infix> html");
  EXPECT_EQ(shown("mover(!html mo\"^\")"), "mover html mo<^ postfix>");
  Tree t("mrow(mo\"(\" !html(mi mo\"+\"))");
  const Node * inner = t.root->children[1]->children[1];
  EXPECT_NE(inner->record.core, inner);
}

/* ---- the form of a place ---- */

TEST(MathForm, FirstAndLastOfSeveralInAGroup) {
  for (const char * name : {"mrow", "math", "mpadded", "msqrt", "mstyle", "unknown"}) {
    std::string n = name;
    /* "If the embellished operator is the first in-flow child of a grouping element, mpadded or msqrt with more than one
       in-flow child (ignoring all space-like children) then it has form prefix." */
    EXPECT_EQ(shown(n + "(mo\"-\" mi)"), n + " mo<- prefix> mi");
    /* "Or, if the embellished operator is the last in-flow child [...] then it has form postfix." */
    EXPECT_EQ(shown(n + "(mi mo\"!\")"), n + " mi mo<! postfix>");
    /* "Otherwise, the embellished operator has form infix." */
    EXPECT_EQ(shown(n + "(mi mo\"+\" mi)"), n + " mi mo<+ infix> mi");
    /* The space-like children are ignored for being first, for being last and in the count. */
    EXPECT_EQ(shown(n + "(mspace mo\"-\" mi)"), n + " mspace_ mo<- prefix> mi");
    EXPECT_EQ(shown(n + "(mi mo\"!\" mtext)"), n + " mi mo<! postfix> mtext_");
    /* So is what is out of flow, which has no place. */
    EXPECT_EQ(shown(n + "(~mo\"a\" mo\"-\" mi mo\"!\" ~mo\"b\")"),
        n + " mo<a infix> mo<- prefix> mi mo<! postfix> mo<b infix>");
  }
  EXPECT_EQ(shown("mrow(mspace mo\"-\" mspace)"), "mrow<- infix> mspace_ mo<- infix> mspace_");
}

TEST(MathForm, AScriptIsPostfixAndABaseIsNot) {
  /* "Or, if the embellished operator is an in-flow child of a scripted element, other than the first in-flow child, then it has
     form postfix." */
  EXPECT_EQ(shown("munderover(mo\"a\" mo\"b\" mo\"c\")"), "munderover<a infix> mo<a infix> mo<b postfix> mo<c postfix>");
  EXPECT_EQ(shown("msub(~mo\"a\" mo\"b\" ~mo\"c\" mo\"d\")"),
      "msub<b infix> mo<a infix> mo<b infix> mo<c infix> mo<d postfix>");
  /* Space-like children are not ignored here. */
  EXPECT_EQ(shown("mover(mspace mo\"a\")"), "mover mspace_ mo<a postfix>");
  EXPECT_EQ(shown("mfrac(mo\"a\" mo\"b\")"), "mfrac<a infix> mo<a infix> mo<b infix>");
}

TEST(MathForm, IsThatOfTheEmbellishedOperatorsOwnPlace) {
  EXPECT_EQ(shown("mrow(msup(mo\"|\" mn) mi)"), "mrow msup<| prefix> mo<| infix> mn mi");
}

/* ---- the text's rules, read again ---- */

/* The definitions as the text has them: recursive, asked on demand, and with no thought for their cost. */
struct Naive {
  static std::vector<const Node *> flow(const Node * n) {
    std::vector<const Node *> v;
    std::copy_if(n->children.begin(), n->children.end(), std::back_inserter(v), [](const Node * c) { return c->in_flow; });
    return v;
  }
  static bool grouping(const Node * n) { return n->kind == GLAY_MATH_BOX_GROUP; }
  static bool space_like(const Node * n) {
    std::vector<const Node *> f = flow(n);
    return n->name == "mtext" || n->name == "mspace" || (grouping(n) && std::all_of(f.begin(), f.end(), space_like));
  }
  static const Node * core(const Node * n) {
    std::vector<const Node *> f = flow(n);
    if (n->name == "mo") {
      return n;
    }
    if (n->kind == GLAY_MATH_BOX_SCRIPTED || n->name == "mfrac") {
      return f.empty() ? nullptr : core(f[0]);
    }
    if (!grouping(n) || std::count_if(f.begin(), f.end(), core) != 1 ||
        std::count_if(f.begin(), f.end(), space_like) != (long)f.size() - 1) {
      return nullptr;
    }
    return core(*std::find_if(f.begin(), f.end(), core));
  }
  static GLAY_MathForm form(const Node * n, const Node * root) {
    const Node * p = n->parent;
    if (n == root || !n->in_flow) {
      return GLAY_MATH_FORM_INFIX;
    }
    std::vector<const Node *> f = flow(p);
    if (p->kind == GLAY_MATH_BOX_SCRIPTED) {
      return n == f[0] ? GLAY_MATH_FORM_INFIX : GLAY_MATH_FORM_POSTFIX;
    }
    f.erase(std::remove_if(f.begin(), f.end(), space_like), f.end());
    if ((grouping(p) || p->name == "msqrt") && f.size() > 1) {
      return n == f.front() ? GLAY_MATH_FORM_PREFIX : n == f.back() ? GLAY_MATH_FORM_POSTFIX : GLAY_MATH_FORM_INFIX;
    }
    return GLAY_MATH_FORM_INFIX;
  }
};

struct Random {
  uint32_t state;
  unsigned below(unsigned n) {
    state = state * 1664525u + 1013904223u;
    return (state >> 16) % n;
  }
};

Node * grow(Tree & t, Random & r, int depth) {
  static const char * const inner[] = {"mrow", "mrow", "mrow", "mpadded", "msup", "munderover", "mfrac", "msqrt", "mtd"};
  static const char * const leaf[] = {"mo", "mo", "mo", "mspace", "mspace", "mtext", "mi", "mrow", "html"};
  bool branch = depth > 0 && r.below(3) != 0;
  Node * n = t.add(branch ? inner[r.below(9)] : leaf[r.below(9)]);
  n->in_flow = r.below(6) != 0;
  for (unsigned i = branch ? r.below(5) : 0; i > 0; --i) {
    n->children.push_back(grow(t, r, depth - 1));
  }
  Tree::link(n);
  return n;
}

void each(Node * n, std::vector<Node *> & out) {
  out.push_back(n);
  for (Node * c : n->children) {
    each(c, out);
  }
}

/* How many embellished operators there were, so that a run over trees that have none is seen. */
size_t expect_as_the_text(Tree & t) {
  std::vector<Node *> nodes;
  each(t.root, nodes);
  size_t embellished = 0;
  for (const Node * n : nodes) {
    EXPECT_EQ(n->record.core, Naive::core(n)) << t.show();
    EXPECT_EQ(n->record.space_like, Naive::space_like(n)) << t.show();
    EXPECT_FALSE(n->record.space_like && n->record.core != nullptr);
    if (n->record.core != nullptr) {
      ++embellished;
      EXPECT_EQ(n->record.placed, Naive::form(n, t.root)) << t.show();
    }
  }
  return embellished;
}

TEST(MathEmbellished, RandomTreesAreAsTheDefinitionsReadOnDemand) {
  Random r = {1};
  size_t embellished = 0;
  for (int i = 0; i < 2000 && !HasFailure(); ++i) {
    Tree t;
    t.root = grow(t, r, 5);
    t.embellish();
    embellished += expect_as_the_text(t);
  }
  EXPECT_GT(embellished, 4000u);
}

/* ---- changes ---- */

struct Answer {
  const void * core;
  bool space_like;
  GLAY_MathForm placed;
};

TEST(MathEmbellishUpdate, RandomChangesGiveWhatATreeFromScratchHasAndAreReported) {
  Random r = {2};
  size_t reported = 0;
  for (int i = 0; i < 800 && !HasFailure(); ++i) {
    Tree t;
    t.root = grow(t, r, 5);
    t.embellish();
    for (int step = 0; step < 12 && !HasFailure(); ++step) {
      std::vector<Node *> nodes;
      each(t.root, nodes);
      std::map<const Node *, Answer> before;
      for (Node * n : nodes) {
        before[n] = {n->record.core, n->record.space_like, n->record.placed};
      }
      Node * box = nodes[r.below((unsigned)nodes.size())];
      size_t place = r.below((unsigned)box->children.size() + 1);
      if (place == box->children.size() || r.below(3) == 0) {
        Node * added = grow(t, r, 2);
        t.embellish(added);
        box->children.insert(box->children.begin() + (long)place, added);
      }
      else if (r.below(2) == 0) {
        box->children.erase(box->children.begin() + (long)place);
      }
      else {
        box->children[place]->in_flow = !box->children[place]->in_flow;
      }
      Tree::link(box);
      t.update(box);
      expect_as_the_text(t);

      nodes.clear();
      each(t.root, nodes);
      std::set<const Node *> want;
      for (Node * n : nodes) {
        auto old = before.find(n);
        if (old != before.end() &&
            (old->second.core != n->record.core || old->second.space_like != n->record.space_like ||
                (n->record.core != nullptr && old->second.placed != n->record.placed))) {
          want.insert(n);
        }
      }
      std::set<const Node *> got;
      for (const Node * n : t.reported) {
        if (before.count(n) != 0) { /* the place of one that was added is news too */
          got.insert(n);
        }
      }
      EXPECT_EQ(got, want) << t.show();
      reported += got.size();
    }
  }
  EXPECT_GT(reported, 1000u);
}

TEST(MathEmbellishUpdate, StopsAtTheFirstAncestorThatStaysAsItWas) {
  Tree t("math(mrow(mrow(mrow(mi mo\"+\" mi))))");
  Node * inner = t.find("mo")->parent;
  t.calls = 0;
  t.update(inner);
  size_t one = t.calls;
  /* Losing its last operand changes an operator's place and nothing above the row. */
  inner->children.pop_back();
  Tree::link(inner);
  t.calls = 0;
  t.update(inner);
  EXPECT_LE(t.calls, one);
  EXPECT_EQ(t.reported, (std::multiset<const Node *>{t.find("mo")}));
  EXPECT_EQ(t.show(), "math mrow mrow mrow mi mo<+ postfix>");
  /* Losing the other makes the row, and all above it, embellished. */
  inner->children.erase(inner->children.begin());
  Tree::link(inner);
  t.update(inner);
  EXPECT_EQ(t.show(), "math<+ infix> mrow<+ infix> mrow<+ infix> mrow<+ infix> mo<+ infix>");
  EXPECT_EQ(t.reported.size(), 5u);
}

TEST(MathEmbellishUpdate, DoesNotLookAboveTheRoot) {
  Tree t("mrow(mrow(mo\"+\"))");
  Node * inner = t.root->children[0];
  Node * outer = t.root;
  t.root = inner;
  inner->children.clear();
  t.update(inner);
  EXPECT_EQ(inner->record.core, nullptr);
  EXPECT_NE(outer->record.core, nullptr);
}

TEST(MathEmbellishUpdate, TheReportMayBeLeftOut) {
  Tree t("mrow(mi mo\"+\")");
  GLAY_MathTree callbacks = t.callbacks();
  callbacks.changed = nullptr;
  t.root->children.erase(t.root->children.begin());
  Tree::link(t.root);
  glay__math_embellish_update(&callbacks, t.root, t.root);
  EXPECT_EQ(t.show(), "mrow<+ infix> mo<+ infix>");
}

/* ---- cost ---- */

struct Cost {
  size_t first, update;
  size_t stack;
};

/* An mo in `depth` elements that are embellished with it, each with a script or a space beside it. */
Cost deep(size_t depth) {
  Tree t;
  t.root = t.add("mrow");
  Node * at = t.root;
  for (size_t i = 0; i < depth; ++i) {
    static const char * const names[] = {"mrow", "munder", "msub", "mfrac"};
    Node * n = t.add(names[i % 4]);
    at->children = {n, t.add("mspace")};
    Tree::link(at);
    at = n;
  }
  Node * mo = t.add("mo");
  at->children = {mo};
  Tree::link(at);
  t.embellish();
  EXPECT_EQ(t.root->record.core, mo);
  Cost c;
  c.first = t.calls;
  at->children.clear();
  t.calls = 0;
  t.update(at);
  EXPECT_EQ(t.root->record.core, nullptr);
  c.update = t.calls;
  c.stack = t.high - t.low;
  return c;
}

Cost wide(size_t width) {
  Tree t;
  t.root = t.add("mrow");
  for (size_t i = 0; i < width; ++i) {
    t.root->children.push_back(t.add(i % 2 == 0 ? "mo" : "mspace"));
  }
  Tree::link(t.root);
  t.embellish();
  EXPECT_EQ(t.root->children[0]->record.placed, GLAY_MATH_FORM_PREFIX);
  Cost c;
  c.first = t.calls;
  t.root->children.erase(t.root->children.begin());
  t.calls = 0;
  t.update(t.root);
  EXPECT_EQ(t.root->children[1]->record.placed, GLAY_MATH_FORM_PREFIX);
  c.update = t.calls;
  c.stack = t.high - t.low;
  return c;
}

TEST(MathEmbellishCost, IsLinearInDepthAndInWidth) {
  for (Cost (*shape)(size_t) : {deep, wide}) {
    Cost once = shape(10000);
    Cost twice = shape(20000);
    /* Twice the boxes, at most twice the calls and the few of the boxes at the ends. */
    EXPECT_LE(twice.first, 2 * once.first + 50);
    EXPECT_LE(twice.update, 2 * once.update + 50);
    /* And no more than a small number for each box: `deep` has two boxes a level. */
    EXPECT_LE(once.first, 10000u * 2 * 15);
    EXPECT_LE(once.update, 10000u * 2 * 15);
  }
}

TEST(MathEmbellishCost, TheStackDoesNotGrowWithTheTree) {
  EXPECT_LE(deep(200000).stack, deep(10).stack + 256);
  EXPECT_LE(wide(200000).stack, wide(10).stack + 256);
}

/* ---- properties ---- */

int64_t px(GLAY_Unit u) {
  EXPECT_EQ(glay_unit_to_raw(u) % GLAY_UNIT_PER_PX, 0);
  return glay_unit_to_raw(u) / GLAY_UNIT_PER_PX;
}

GLAY_Unit from_px(int v) { return glay_unit_from_px_int(v, nullptr); }

struct Source {
  int fail_text = 0;
  GLAY_MathOperatorAttribute fail_length = GLAY_MATH_ATTRIBUTE_FORM; /* which is no length: none fails */
  std::string lent;

  static const char * name(GLAY_MathOperatorAttribute a) {
    static const char * const names[] = {
        "form", "stretchy", "symmetric", "largeop", "movablelimits", "lspace", "rspace", "minsize", "maxsize"};
    return names[a];
  }

  /* Each string is lent until the next call: the block it was in is gone by then. */
  const char * lend(const std::string & s, size_t * length) {
    lent.assign(s);
    *length = s.size();
    return lent.data();
  }

  GLAY_MathOperatorSource callbacks() {
    GLAY_MathOperatorSource s;
    s.user = this;
    s.text = [](void * u, const void * core, const char ** text, size_t * length, GLAY_Error *) {
      Source * self = static_cast<Source *>(u);
      const Node * n = static_cast<const Node *>(core);
      if (self->fail_text != 0) {
        return GLAY_ERR_OOM;
      }
      *length = 99; /* means nothing without a text */
      *text = n->not_only_text ? nullptr : self->lend(n->text, length);
      return GLAY_OK;
    };
    s.attribute = [](void * u, const void * core, GLAY_MathOperatorAttribute a, size_t * length) -> const char * {
      const Node * n = static_cast<const Node *>(core);
      EXPECT_LT(a, GLAY_MATH_ATTRIBUTE_LSPACE);
      auto it = n->attributes.find(name(a));
      return it == n->attributes.end() ? nullptr : static_cast<Source *>(u)->lend(it->second, length);
    };
    /* Reads "3px" and "50%", and calls anything else invalid. A caller's own reading is all of CSS's. */
    s.length = [](void * u, const void * core, GLAY_MathOperatorAttribute a, GLAY_Unit basis, bool * given, GLAY_Unit * out,
                   bool * clamped, GLAY_Error *) {
      Source * self = static_cast<Source *>(u);
      const Node * n = static_cast<const Node *>(core);
      self->lent.assign(self->lent.size(), '?');
      EXPECT_GE(a, GLAY_MATH_ATTRIBUTE_LSPACE);
      if (self->fail_length == a) {
        return GLAY_ERR_OOM;
      }
      auto it = n->attributes.find(name(a));
      *given = false;
      if (it == n->attributes.end()) {
        return GLAY_OK;
      }
      char * end = nullptr;
      long v = strtol(it->second.c_str(), &end, 10);
      if (std::string(end) == "px") {
        *given = true;
        *out = glay_unit_from_px_int((int32_t)v, clamped);
      }
      else if (std::string(end) == "%") {
        *given = true;
        *out = glay_unit_mul_div(basis, (int32_t)v, 100, GLAY_ROUND_ZERO, clamped);
      }
      return GLAY_OK;
    };
    s.em = [](void *, const void * core) { return from_px(static_cast<const Node *>(core)->em); };
    return s;
  }
};

GLAY_MathOperatorProperties properties_of(const Node * n) {
  Source source;
  GLAY_MathOperatorSource s = source.callbacks();
  GLAY_MathOperatorProperties p;
  bool clamped = false;
  EXPECT_EQ(glay__math_operator_properties(&s, &n->record, &p, &clamped, nullptr), GLAY_OK);
  EXPECT_FALSE(clamped);
  return p;
}

/* "form lspace rspace properties". */
std::string properties(const Node * n) {
  GLAY_MathOperatorProperties p = properties_of(n);
  std::string s = std::string(FORMS[p.form]) + " " + std::to_string(px(p.lspace)) + " " + std::to_string(px(p.rspace));
  s += p.stretchy ? " stretchy" : "";
  s += p.symmetric ? " symmetric" : "";
  s += p.largeop ? " largeop" : "";
  s += p.movablelimits ? " movablelimits" : "";
  s += p.stretches_inline ? " inline" : "";
  return s;
}

/* Of the first box named `name` (by default the first mo) of a tree. */
std::string of(const std::string & written, const std::string & name = "mo") {
  Tree t(written);
  return properties(t.find(name));
}

TEST(MathOperatorProperties, TheTextsExampleOfABinaryPlus) {
  /* "In the following example, the mo element is used for the binary operator +. Default spacing is symmetric around that
     operator. A tighter spacing is used if you rely on the form attribute to force it to be treated as a prefix operator.
     Spacing can also be specified explicitly using the lspace and rspace attributes." */
  EXPECT_EQ(of("math(mi mo\"+\" mi)"), "infix 4 4");
  EXPECT_EQ(of("math(mi mo{form=prefix}\"+\" mi)"), "prefix 0 0");
  EXPECT_EQ(of("math(mi mo{lspace=2px;rspace=0px}\"+\" mi)"), "infix 2 0");
}

TEST(MathOperatorProperties, TheTextsExamplesOfFencesAndSums) {
  EXPECT_EQ(of("mrow(mo\"(\" mi mo\")\")"), "prefix 0 0 stretchy symmetric");
  EXPECT_EQ(of("mrow(mi mo\")\")"), "postfix 0 0 stretchy symmetric");
  /* "one can change that with the largeop attribute"; "with the movablelimits attribute" */
  EXPECT_EQ(of("munder(mo\"\u2211\" mi)"), "infix 3 3 symmetric largeop movablelimits");
  EXPECT_EQ(of("munder(mo{largeop=false;movablelimits=false}\"\u2211\" mi)"), "infix 3 3 symmetric");
  /* "One can override default stretch behavior with the stretchy attribute e.g. to force an unstretched arrow." */
  EXPECT_EQ(of("mrow(mo\"\u2191\" mspace)"), "infix 5 5 stretchy");
  EXPECT_EQ(of("mrow(mo{stretchy=false}\"\u2191\" mspace)"), "infix 5 5");
}

TEST(MathOperatorProperties, TheFormAttributeComesBeforeThePlace) {
  /* "If the form attribute is present and valid on the core operator, then its ASCII lowercased value is used." */
  EXPECT_EQ(of("mrow(mo{form=infix}\"-\" mi)"), "infix 4 4");
  EXPECT_EQ(of("mrow(mi mo{form=prefix}\"|\")"), "prefix 0 0 stretchy symmetric");
  EXPECT_EQ(of("mrow(mo{form=postfix}\"|\" mi)"), "postfix 0 0 stretchy symmetric");
  EXPECT_EQ(of("mrow(mo{form=INfix}\"-\" mi)"), "infix 4 4");
  /* On the core operator, and so for every box embellished by it. */
  EXPECT_EQ(of("mrow(msup(mo{form=infix}\"-\" mn) mi)", "msup"), "infix 4 4");
  /* "present and valid": anything else is as if it were absent. */
  for (const char * bad : {"", "prefi", "prefixx", "xnfix", " infix", "infix ", "none", "\u0131nfix"}) {
    EXPECT_EQ(of("mrow(mo{form=" + std::string(bad) + "}\"-\" mi)"), "prefix 0 0") << bad;
  }
}

TEST(MathOperatorProperties, OtherFormsAreTriedOnlyWhereTheAuthorGaveNone) {
  /* "If Category is Default and the form of embellished operator was not explicitly specified as an attribute on its core
     operator: Set Category to the result [...] where Form is infix. If Category is Default, then run the algorithm again
     with Form set to postfix. If Category is Default, then run the algorithm again with Form set to prefix." The form itself
     stays. */
  EXPECT_EQ(of("mrow(mi mo\"(\" mi)"), "infix 0 0 stretchy symmetric");
  EXPECT_EQ(of("mrow(mi mo{form=infix}\"(\" mi)"), "infix 5 5");
  EXPECT_EQ(of("mrow(mi mo{form=INFIX}\"(\" mi)"), "infix 5 5");
  /* An attribute that is not valid specifies nothing. */
  EXPECT_EQ(of("mrow(mi mo{form=none}\"(\" mi)"), "infix 0 0 stretchy symmetric");
}

TEST(MathOperatorProperties, EachBooleanValidInvalidAndMissing) {
  /* "The corresponding stretchy, symmetric, largeop, movablelimits attributes on the mo element, if present, must be a
     boolean", "a string that is an ASCII case-insensitive match to true or false". */
  const std::vector<std::string> names = {"stretchy", "symmetric", "largeop", "movablelimits"};
  for (size_t i = 0; i < names.size(); ++i) {
    /* Default false, by U+002B, and default true, by an operator that has the property. */
    const std::string on = i == 0 ? "(" : "\u2211";
    auto has = [&](const std::string & text, const std::string & value) {
      std::string attribute = value == "-" ? "" : "{" + names[i] + "=" + value + "}";
      return of("mrow(mo" + attribute + "\"" + text + "\" mi)").find(" " + names[i]) != std::string::npos;
    };
    EXPECT_FALSE(has("+", "-")) << names[i];
    EXPECT_TRUE(has(on, "-")) << names[i];
    for (const char * yes : {"true", "TRUE", "tRuE"}) {
      EXPECT_TRUE(has("+", yes)) << names[i] << yes;
    }
    for (const char * no : {"false", "FALSE", "fAlSe"}) {
      EXPECT_FALSE(has(on, no)) << names[i] << no;
    }
    for (const char * bad : {"", "1", "0", "yes", "tru", "truee", "xrue", "xalse", " true", "false ", "\u017ftretchy"}) {
      EXPECT_FALSE(has("+", bad)) << names[i] << bad;
      EXPECT_TRUE(has(on, bad)) << names[i] << bad;
    }
  }
}

TEST(MathOperatorProperties, EachSpaceValidInvalidAndMissing) {
  /* "Percentage values for lspace, rspace are interpreted relative to the value read from the dictionary or to the fallback
     value above." */
  const char * tail = "\"+\" mi)";
  auto with = [&](const std::string & attributes) { return of("mrow(mi mo{" + attributes + "}" + tail); };
  EXPECT_EQ(with("lspace=7px"), "infix 7 4");
  EXPECT_EQ(with("rspace=7px"), "infix 4 7");
  EXPECT_EQ(with("lspace=50%"), "infix 2 4");
  EXPECT_EQ(with("rspace=200%"), "infix 4 8");
  EXPECT_EQ(with("lspace=0px;rspace=0%"), "infix 0 0");
  /* Nothing in the text raises a negative one. */
  EXPECT_EQ(with("lspace=-3px;rspace=-100%"), "infix -3 -4");
  EXPECT_EQ(with("lspace=thickmathspace;rspace="), "infix 4 4");
  EXPECT_EQ(of("mrow(mi mo{rspace=200%}\"abc\" mi)"), "infix 5 10");
  EXPECT_EQ(of("mrow(mi mo{lspace=200%}\",\" mi)"), "infix 0 3");
}

TEST(MathOperatorProperties, AreOfTheCoreOperatorsFont) {
  /* "Font-relative lengths for lspace, rspace, minsize and maxsize rely on the font style of the core operator, not the one of
     the embellished operator." */
  Tree t("mrow(mi mrow(mo\"+\") mi)");
  t.find("mo")->em = 36;
  EXPECT_EQ(properties(t.find("mo")->parent), "infix 8 8");
}

TEST(MathOperatorProperties, TheDictionarysSpaceIsRoundedToTheNearestLength) {
  Tree t("mrow(mi mo\"+\" mi)");
  t.find("mo")->em = 16; /* 4/18 of 1024 is 227.6 */
  EXPECT_EQ(glay_unit_to_raw(properties_of(t.find("mo")).lspace), 228);
}

TEST(MathOperatorProperties, ContentThatIsNotOnlyTextHasTheDefaults) {
  /* "If the core operator contains only text content Content, then set Category [...]": without it the category stays
     Default. */
  Tree t("mrow(mo\"(\" mi)");
  t.find("mo")->not_only_text = true;
  EXPECT_EQ(properties(t.find("mo")), "prefix 5 5");
  EXPECT_EQ(of("mrow(mo mi)"), "prefix 5 5");
}

TEST(MathOperatorProperties, TheStretchAxisIsTheCharacters) {
  /* "The stretch axis of an embellished operator is inline if its core operator contains only text content made of a single
     character c, and that character has inline intrinsic stretch axis." */
  EXPECT_EQ(of("mover(mi mo\"\u2192\")"), "postfix 5 5 stretchy inline");
  EXPECT_EQ(of("mrow(mover(mo\"\u2192\" mi))", "mrow"), "infix 5 5 stretchy inline");
  EXPECT_EQ(of("mover(mi mo\"\u2192\u2192\")"), "postfix 5 5");
  Tree t("mover(mi mo\"\u2192\")");
  t.find("mo")->not_only_text = true;
  EXPECT_FALSE(properties_of(t.find("mo")).stretches_inline);
}

TEST(MathOperatorProperties, TwoOperatorsOfOneCoreEachHaveTheirOwnForm) {
  /* The form is of "the embellished operator", and its place, not its core's. */
  Tree t("mrow(msup(mo\"|\" mn) mi)");
  EXPECT_EQ(properties(t.find("msup")), "prefix 0 0 stretchy symmetric");
  EXPECT_EQ(properties(t.find("mo")), "infix 5 5");
}

TEST(MathOperatorSizes, EachValidInvalidAndMissing) {
  /* "Set minsize to 100%. Set maxsize to infinity."; "Percentage values are interpreted relative to the height of g." */
  auto sizes = [](const std::string & attributes) {
    Tree t("mrow(mrow(mo" + attributes + "\"(\") mi)");
    Source source;
    GLAY_MathOperatorSource s = source.callbacks();
    GLAY_MathOperatorSizes z;
    EXPECT_EQ(glay__math_operator_sizes(&s, &t.root->children[0]->record, from_px(20), &z, nullptr, nullptr), GLAY_OK);
    return std::to_string(px(z.minsize)) + " " + (z.bounded ? std::to_string(px(z.maxsize)) : "infinite");
  };
  EXPECT_EQ(sizes(""), "20 infinite");
  EXPECT_EQ(sizes("{minsize=3px;maxsize=7px}"), "3 7");
  EXPECT_EQ(sizes("{minsize=50%;maxsize=300%}"), "10 60");
  EXPECT_EQ(sizes("{minsize=big;maxsize=infinity}"), "20 infinite");
  EXPECT_EQ(sizes("{maxsize=0px}"), "20 0");
  EXPECT_EQ(sizes("{minsize=-5px;maxsize=-6px}"), "-5 -6");
}

TEST(MathOperatorProperties, AFailedCallbackIsTheCallersError) {
  Tree t("mrow(mo\"(\" mi)");
  const GLAY_MathEmbellishment * record = &t.find("mo")->record;
  GLAY_MathOperatorProperties p;
  GLAY_MathOperatorSizes z;
  Source source;
  GLAY_MathOperatorSource s = source.callbacks();
  source.fail_text = 1;
  EXPECT_EQ(glay__math_operator_properties(&s, record, &p, nullptr, nullptr), GLAY_ERR_OOM);
  source.fail_text = 0;
  for (GLAY_MathOperatorAttribute a : {GLAY_MATH_ATTRIBUTE_LSPACE, GLAY_MATH_ATTRIBUTE_RSPACE}) {
    source.fail_length = a;
    EXPECT_EQ(glay__math_operator_properties(&s, record, &p, nullptr, nullptr), GLAY_ERR_OOM);
    EXPECT_EQ(glay__math_operator_sizes(&s, record, from_px(1), &z, nullptr, nullptr), GLAY_OK);
  }
  for (GLAY_MathOperatorAttribute a : {GLAY_MATH_ATTRIBUTE_MINSIZE, GLAY_MATH_ATTRIBUTE_MAXSIZE}) {
    source.fail_length = a;
    EXPECT_EQ(glay__math_operator_properties(&s, record, &p, nullptr, nullptr), GLAY_OK);
    EXPECT_EQ(glay__math_operator_sizes(&s, record, from_px(1), &z, nullptr, nullptr), GLAY_ERR_OOM);
  }
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
