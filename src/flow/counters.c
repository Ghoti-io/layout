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
 * Counters, quotation marks and the text of generated content (CSS Lists 3, 3.2 and 4; CSS Generated Content 3, 2 to 4),
 * resolved while box generation walks the tree (design.md §12).
 *
 * **Scopes.** The walk calls in tree order: an element that generates a box, then its pseudo-elements and children,
 * then the element's close. A counter instantiated at a depth stays in scope until the element one level up closes,
 * which is the rule of Lists 3 4.4.1: an element inherits its parent's and its preceding siblings' counters, and takes
 * their values from the element just before it in tree order, which with one value per counter is the latest. An
 * instantiation replaces a counter of the same name created at the same depth (the element itself or a preceding
 * sibling, 4.4.2) and nests inside any other.
 *
 * **Values are resolved at the end.** A `reversed()` counter instantiated without a starting value takes one computed
 * from every increment and set in its scope (4.4.2), some of which come after the text that reads it. So every counter
 * keeps its operations, a reading records how many had happened, and glay__counters_finish() replays them from each
 * counter's starting value, clamping to the range of a 32-bit integer at every step (4: "the value must be clamped"),
 * and writes each box's text. Refusals are found during the walk, so they are reported in tree order.
 *
 * **Counter text** is markup's (CSS Counter Styles 3): gmark_css_counter_style_generate() writes each value in the
 * counter style that `counter()`, `counters()` or `list-style-type` names, with the fallback, the range, the negative
 * sign, the pad and the length limit applied there (markup's default limit, 150 code points; past it, and outside the
 * range, the fallback style's representation). A marker string is its own style's prefix, the representation and its
 * own style's suffix, never a fallback's; `counters()` joins its values with its separator, each in the style; a
 * <symbolic-glyph> is the predefined style's symbol alone; a `list-style-type` string is that string. `decimal` and an
 * omitted style need nothing from the tree; any other name is looked up through the styled tree's `counter_style`, in
 * the tree scope of the declaration that wrote it, and a `symbols()` value is made into a style kept until the next
 * reset. A style that can put an image in the text (an image symbol, prefix, suffix, pad or negative sign, its own or a
 * fallback's) makes the pseudo-element's text go into text runs, as images in its content do: markup's generator lists
 * the images of a representation with the text (GMARK_CSS_Counter_Text's `images`), and at the end the run whose text
 * has some is split there into text runs and anonymous inline replaced elements (glay__counters_finish()).
 *
 * **Images** in a content list, and a marker image, are anonymous inline replaced elements among the pseudo-element's
 * boxes (CSS Generated Content 3, 2; CSS Lists 3, 3.2): the context makes them (GLAY_GenContent's `image`), and the text
 * around them goes into text runs of the pseudo-element's style it makes (`segment`), each one a target here.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "flow_internal.h"
#include "quotes_internal.h"
#include "text_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct Instance {
  const char * name; /* the counter's name, in a style that outlives the walk */
  size_t name_length;
  bool reversed;
  bool has_initial; /* false: a reversed counter whose starting value is computed at the end */
  int64_t initial;
  size_t ops; /* its operations so far */
  uint64_t born; /* how many counters were instantiated before it, and it (a style containment boundary compares) */
  uint64_t from, to; /* the sequence numbers it came into scope and went out of it at; `to` 0: it did not */
  bool implicit;  /* instantiated by counter-increment or counter-set finding none (4.4.2), not by counter-reset */
  size_t of;      /* it stands for this one, before it in the list, from that one's value after `of_ops` operations (glay__counters_again_from()); */
  size_t of_ops;  /* else SIZE_MAX */
  int64_t now;    /* its value as the walk stands, where it is known then: not a reversed counter's without a starting value */
  GLAY_Box * owner; /* the element whose own properties made it, once that element has ended (glay__counters_own()) */
  bool unknown;   /* its value is not what a walk of the whole tree gives: content that counted was not walked again */
} Instance;

typedef struct Op {
  size_t inst;
  uint64_t seq; /* the element or pseudo-element that did it */
  bool set;     /* a set, or an increment */
  int64_t amount;
} Op;

/* A counter made, moved or read: which of the touches it was, and when the counter was born (0: the touch depends on
   there being none). Kept with births rising, so that the least born since any touch is found by search. */
typedef struct Low {
  uint64_t at;
  uint64_t born;
} Low;

typedef struct Scope {
  size_t inst;
  size_t depth; /* the depth of the element that instantiated it */
  bool closed;  /* that element has ended: it is a preceding sibling of the element at hand or of an ancestor, not an ancestor */
} Scope;

typedef struct Snap {
  size_t inst;
  size_t k;      /* the counter's value after its first `k` operations */
  int64_t value; /* its value, where `inst` is SNAP_VALUE: that of no counter here */
} Snap;
#define SNAP_VALUE SIZE_MAX

typedef enum PieceKind {
  PIECE_TEXT,     /* `text` alone */
  PIECE_COUNTERS, /* the values of snapshots `snap` to `snap + snaps` in `style`, joined by `text` (counter(), counters()) */
  PIECE_MARKER,   /* `style`'s prefix, the value of snapshot `snap` in `style`, its suffix (a marker string) */
  PIECE_GLYPH     /* `style`'s symbol, a predefined symbolic style without its prefix or suffix (a <symbolic-glyph>) */
} PieceKind;

typedef struct Piece {
  PieceKind kind;
  const char * text;
  size_t length;
  size_t snap, snaps;
  const GMARK_CSS_Counter_Style * style; /* NULL: decimal */
  GMARK_CSS_Flow flow;                   /* of the element that shows it (the disclosure styles read it) */
} Piece;

typedef struct Target {
  GLAY_Box * box; /* NULL: */
  GLAY_PseudoText * said;
  size_t piece, pieces;
  bool images; /* a text run whose pieces' styles can make an image (counter_style()) */
} Target;

struct GLAY_Counters {
  const GLAY_Allocator * a;
  size_t depth;        /* the depth the next element or pseudo-element is at */
  uint64_t seq;
  uint64_t quote_depth; /* CSS Generated Content 3, 4.2 */
  uint64_t touches;     /* counters made, changed or read, and quotes, since the reset (glay__counters_stand()) */
  uint64_t quotes;      /* and the quotes among them */
  bool outside;         /* some counter is in scope that this walk does not have (glay__counters_outside()) */
  Low * low;
  size_t low_count, low_cap;
  uint64_t absent_items; /* `list-item` counters instantiated because none was in scope */
  bool lost;             /* an unknown counter was read (glay__counters_lost()) */
  uint64_t births;      /* counters instantiated since the reset */
  bool pages;           /* `pages` is the number of pages: nothing changes it (glay__counters_seed()) */
  bool implied;         /* `page 1` is among the increments (glay__counters_page()) */
  bool pages_read; /* since glay__counters_begin(): something has asked for `pages` */
  bool note, notes, renumbered; /* the next element is a footnote, or the root of a document that may have some; `note_start` is given */
  int64_t note_start;
  char * names;         /* the names of the counters, once the walk is over: a style they were in may go */
  bool symbol_images;   /* the pseudo-element being generated reads a counter style that can make an image */
  /* The style-contained elements open (CSS Containment 2, 3.4): each one's depth, the births before its subtree (its own
     properties' included), and the quote depth there. A counter born before the innermost one is from outside it. */
  struct {
    size_t depth;
    uint64_t births;
    uint64_t quotes;
  } * bounds;
  size_t bound_count, bound_cap;
  Instance * inst;
  size_t inst_count, inst_cap;
  Op * ops;
  size_t op_count, op_cap;
  Scope * scope;
  size_t scope_count, scope_cap;
  Snap * snaps;
  size_t snap_count, snap_cap;
  Piece * pieces;
  size_t piece_count, piece_cap;
  Target * targets;
  size_t target_count, target_cap;
  const GLAY_StyledTree * tree;    /* where counter style names are looked up */
  struct GLAY_LangTable * langs; /* the layout's */
  bool styles_read;                /* a name was looked up since the reset */
  uint64_t styles_version;         /* the definitions' version as the last lookup gave it */
  GMARK_CSS_Counter_Style ** owned; /* the styles of symbols() values, freed at the next reset */
  size_t owned_count, owned_cap;
  /* Text settled during the walk (glay__counters_settle()) that read a reversed counter whose starting value is computed
     at the end (`unsure`): the generation is done again (`again`), with each counter's starting value from this one
     (`known`, by the order the counters were instantiated in, which the same tree and styles give again). */
  bool unsure, again;
  bool forked; /* some counter stands for another */
  int64_t * known;
  size_t known_count;
  GLAY_CounterRefFn refs; /* what cross-references show, asked with `refs_user`; NULL: nothing */
  void * refs_user;
};

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* Room for `need` items of `size` bytes in `p` (capacity `*cap`): the grown array, or NULL (and `p` untouched). */
static void * grow(const GLAY_Allocator * a, void * p, size_t * cap, size_t need, size_t size) {
  size_t n = *cap ? *cap : 16;
  void * g;
  if (need <= *cap) {
    return p;
  }
  while (n < need) {
    if (n > SIZE_MAX / 2) {
      return NULL;
    }
    n *= 2;
  }
  if (n > SIZE_MAX / size) {
    return NULL;
  }
  g = a->realloc_fn(a->ctx, p, n * size);
  if (g) {
    *cap = n;
  }
  return g;
}

#define GROW(c, field, count, cap)                                                                                     \
  do {                                                                                                                 \
    void * g_ = grow((c)->a, (c)->field, &(c)->cap, (c)->count + 1, sizeof *(c)->field);                                \
    if (!g_) {                                                                                                         \
      return fail(error, GLAY_ERR_OOM, "Out of memory resolving counters", NULL);                                     \
    }                                                                                                                  \
    memcpy(&(c)->field, &g_, sizeof g_);                                                                               \
  } while (0)

GLAY_Result glay__counters_create(const GLAY_Allocator * a, GLAY_Counters ** out, GLAY_Error * error) {
  GLAY_Counters * c = (GLAY_Counters *)a->calloc_fn(a->ctx, 1, sizeof *c);
  if (!c) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making the counters", NULL);
  }
  c->a = a;
  *out = c;
  return GLAY_OK;
}

static void free_owned(GLAY_Counters * c) {
  for (size_t i = 0; i < c->owned_count; i++) {
    gmark_css_counter_style_free(c->owned[i]);
  }
  c->owned_count = 0;
}

void glay__counters_destroy(GLAY_Counters * c) {
  if (!c) {
    return;
  }
  free_owned(c);
  c->a->free_fn(c->a->ctx, c->owned);
  c->a->free_fn(c->a->ctx, c->inst);
  c->a->free_fn(c->a->ctx, c->bounds);
  c->a->free_fn(c->a->ctx, c->low);
    c->a->free_fn(c->a->ctx, c->ops);
  c->a->free_fn(c->a->ctx, c->scope);
  c->a->free_fn(c->a->ctx, c->snaps);
  c->a->free_fn(c->a->ctx, c->pieces);
  c->a->free_fn(c->a->ctx, c->targets);
  c->a->free_fn(c->a->ctx, c->known);
  c->a->free_fn(c->a->ctx, c->names);
  c->a->free_fn(c->a->ctx, c);
}

void glay__counters_reset(GLAY_Counters * c, const GLAY_StyledTree * tree, struct GLAY_LangTable * langs) {
  free_owned(c);
  c->tree = tree;
  c->langs = langs;
  c->pages = false;
  c->styles_read = false;
  c->styles_version = 0;
  c->depth = 0;
  c->seq = 0;
  c->quote_depth = 0;
  c->touches = c->quotes = 0;
  c->outside = false;
  c->births = 0;
  c->low_count = 0;
  c->absent_items = 0;
  c->lost = false;
  c->bound_count = 0;
  c->note = c->notes = false;
  c->inst_count = c->op_count = c->scope_count = c->snap_count = c->piece_count = c->target_count = 0;
  c->unsure = c->forked = false;
  if (c->again) {
    c->again = false; /* the second generation: `known` holds the first's starting values */
  }
  else {
    c->a->free_fn(c->a->ctx, c->known);
    c->known = NULL;
    c->known_count = 0;
  }
}

static size_t innermost(const GLAY_Counters * c, const char * name, size_t length);

void glay__counters_stand(const GLAY_Counters * c, GLAY_CounterStand * out) {
  out->touches = c->touches;
  out->quotes = c->quotes;
  out->none_in_scope = !c->scope_count && !c->outside;
  out->births = c->births;
  out->absent_items = c->absent_items;
}

bool glay__counters_contained(const GLAY_Counters * c, uint64_t touches, uint64_t births) {
  size_t first = 0, last = c->low_count; /* the first of the touches after `touches`: the least born of them */
  while (first < last) {
    const size_t mid = first + (last - first) / 2;
    if (c->low[mid].at <= touches) {
      first = mid + 1;
    }
    else {
      last = mid;
    }
  }
  return first == c->low_count || c->low[first].born > births;
}

bool glay__counters_lost(const GLAY_Counters * c) {
  return c->lost;
}

bool glay__counters_item(const GLAY_Counters * c, int64_t * value) {
  const size_t i = innermost(c, "list-item", 9);
  *value = 0;
  if (i == SIZE_MAX) {
    return false;
  }
  const Instance * in = &c->inst[c->scope[i].inst];
  if (in->unknown || (in->reversed && !in->has_initial)) {
    *value = INT64_MIN; /* in scope, and no number to compare */
  }
  else {
    *value = in->now;
  }
  return true;
}

void glay__counters_own(GLAY_Counters * c, uint64_t births, GLAY_Box * owner, bool unknown) {
  for (size_t i = c->scope_count; i-- > 0 && c->scope[i].depth + 1 >= c->depth;) {
    Instance * in = &c->inst[c->scope[i].inst];
    if (c->scope[i].depth + 1 == c->depth && in->born > births) {
      in->owner = owner;
      in->unknown = in->unknown || unknown;
    }
  }
}

bool glay__counters_reaches_on(const GLAY_Counters * c, uint64_t births) {
  for (size_t i = c->scope_count; i-- > 0 && c->scope[i].depth + 1 >= c->depth;) {
    const Instance * in = &c->inst[c->scope[i].inst];
    if (c->scope[i].depth + 1 == c->depth && in->born > births && in->reversed && !in->has_initial) {
      return true;
    }
  }
  return false;
}

void glay__counters_outside(GLAY_Counters * c) {
  c->outside = true;
}

void glay__counters_refs(GLAY_Counters * c, GLAY_CounterRefFn fn, void * user) {
  c->refs = fn;
  c->refs_user = user;
}

/* ---- content that is walked again ---- */

typedef struct Open {
  Scope scope;
  size_t ops; /* of the counter, then */
} Open;

/* What of the counters is of where the walk is. */
typedef struct Stand {
  Open * open;
  size_t open_count;
  uint64_t quote_depth;
} Stand;

struct GLAY_CounterMark {
  Stand then; /* at the mark */
  Stand now;  /* and where the walk was before it went back there */
};

static GLAY_Result stand_take(const GLAY_Counters * c, Stand * s, GLAY_Error * error) {
  s->open_count = c->scope_count;
  s->quote_depth = c->quote_depth;
  if (c->scope_count && !(s->open = (Open *)c->a->calloc_fn(c->a->ctx, c->scope_count, sizeof *s->open))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory keeping the counters in scope", NULL);
  }
  for (size_t i = 0; i < c->scope_count; i++) {
    s->open[i] = (Open){c->scope[i], c->inst[c->scope[i].inst].ops};
  }
  return GLAY_OK;
}

GLAY_Result glay__counters_mark(const GLAY_Counters * c, GLAY_CounterMark ** out, GLAY_Error * error) {
  GLAY_CounterMark * m = (GLAY_CounterMark *)c->a->calloc_fn(c->a->ctx, 1, sizeof *m);
  if (!m) {
    return fail(error, GLAY_ERR_OOM, "Out of memory keeping the counters in scope", NULL);
  }
  *out = m; /* (freed with what it is kept in) */
  return stand_take(c, &m->then, error);
}

void glay__counters_mark_free(const GLAY_Allocator * a, GLAY_CounterMark * m) {
  if (m) {
    a->free_fn(a->ctx, m->then.open);
    a->free_fn(a->ctx, m->now.open);
    a->free_fn(a->ctx, m);
  }
}

GLAY_Result glay__counters_again_from(GLAY_Counters * c, GLAY_CounterMark * m, GLAY_Error * error) {
  GLAY_Result r = stand_take(c, &m->now, error);
  c->scope_count = 0;
  for (size_t i = 0; r == GLAY_OK && i < m->then.open_count; i++) {
    const Open * at = &m->then.open[i];
    GROW(c, inst, inst_count, inst_cap);
    GROW(c, scope, scope_count, scope_cap);
    Instance * in = &c->inst[c->inst_count];
    *in = c->inst[at->scope.inst];
    in->of = at->scope.inst;
    in->of_ops = at->ops;
    in->ops = 0;
    in->from = c->seq;
    in->to = 0;
    c->scope[c->scope_count] = at->scope;
    c->scope[c->scope_count++].inst = c->inst_count++;
  }
  c->quote_depth = m->then.quote_depth;
  c->forked = true;
  return r;
}

void glay__counters_back(GLAY_Counters * c, GLAY_CounterMark * m) {
  c->seq++;
  for (size_t i = 0; i < c->scope_count; i++) {
    c->inst[c->scope[i].inst].to = c->seq;
  }
  /* (There was room for them.) */
  for (size_t i = 0; i < m->now.open_count; i++) {
    c->scope[i] = m->now.open[i].scope;
  }
  c->scope_count = m->now.open_count;
  c->quote_depth = m->now.quote_depth;
  c->a->free_fn(c->a->ctx, m->now.open);
  memset(&m->now, 0, sizeof m->now);
}

uint64_t glay__counters_now(const GLAY_Counters * c) {
  return c->seq;
}

uint64_t glay__counters_tick(GLAY_Counters * c) {
  return ++c->seq;
}

bool glay__counters_again(const GLAY_Counters * c) {
  return c->again;
}

size_t glay__counters_target_count(const GLAY_Counters * c) {
  return c->target_count;
}

/* ---- values ---- */

static int64_t clamp32(int64_t v) {
  return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : v;
}

/* A counter of value `v` after `o`: set to a value in the range, or incremented, unless that would take it out of the range:
   such an increment is ignored, as the Working Group resolved (csswg-drafts #9029) and both pinned browsers have it. */
static int64_t counted(int64_t v, const Op * o) {
  const int64_t to = v + o->amount;
  return o->set ? clamp32(o->amount) : to == clamp32(to) ? to : v;
}

/* An `<integer>` of a computed counter property. */
static GLAY_Result integer(const GMARK_CSS_Value * v, int64_t * out, GLAY_Error * error) {
  double d;
  if (v->kind != GMARK_CSS_VAL_INTEGER && v->kind != GMARK_CSS_VAL_NUMBER) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a counter value that is not an integer", "counter");
  }
  d = v->number;
  *out = d >= (double)INT32_MAX ? INT32_MAX : d <= (double)INT32_MIN ? INT32_MIN : (int32_t)d;
  return GLAY_OK;
}

static bool name_is(const char * name, size_t length, const char * word) {
  return length == strlen(word) && memcmp(name, word, length) == 0;
}

/* ASCII case-insensitive, as CSS keywords and function names are. */
static bool text_is(const GMARK_CSS_Value * v, const char * word) {
  size_t n = strlen(word);
  if (!v->text.data || v->text.length != n) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char ch = v->text.data[i];
    if (ch >= 'A' && ch <= 'Z') {
      ch = (char)(ch - 'A' + 'a');
    }
    if (ch != word[i]) {
      return false;
    }
  }
  return true;
}

GLAY_ContentFunction glay__content_function(const GMARK_CSS_Value * v) {
  static const char * const images[] = {"image", "image-set", "-webkit-image-set", "cross-fade", "element", "paint",
      "linear-gradient", "radial-gradient", "conic-gradient", "repeating-linear-gradient", "repeating-radial-gradient",
      "repeating-conic-gradient", "-webkit-linear-gradient", "-webkit-radial-gradient", "-webkit-repeating-linear-gradient",
      "-webkit-repeating-radial-gradient", "-webkit-gradient", "-webkit-cross-fade", "light-dark", "filter"};
  if (v->kind != GMARK_CSS_VAL_FUNCTION) {
    return GLAY_CONTENT_FN_UNKNOWN;
  }
  if (text_is(v, "counter")) {
    return GLAY_CONTENT_FN_COUNTER;
  }
  if (text_is(v, "counters")) {
    return GLAY_CONTENT_FN_COUNTERS;
  }
  if (text_is(v, "target-counter") || text_is(v, "target-counters") || text_is(v, "target-text")) {
    return GLAY_CONTENT_FN_TARGET;
  }
  if (text_is(v, "string") || text_is(v, "content")) {
    return GLAY_CONTENT_FN_NAMED_STRING;
  }
  if (text_is(v, "element")) {
    const GMARK_CSS_Value * first = NULL;
    size_t count = 0;
    glay__content_arguments(v, &first, &count, 1);
    return first && first->kind == GMARK_CSS_VAL_CUSTOM_IDENT ? GLAY_CONTENT_FN_RUNNING : GLAY_CONTENT_FN_IMAGE; /* (the image of an element names it by its id) */
  }
  if (text_is(v, "leader")) {
    return GLAY_CONTENT_FN_LEADER;
  }
  for (size_t i = 0; i < sizeof images / sizeof images[0]; i++) {
    if (text_is(v, images[i])) {
      return GLAY_CONTENT_FN_IMAGE;
    }
  }
  return GLAY_CONTENT_FN_UNKNOWN;
}

/* ---- scopes ---- */

/* One more touch, of a counter born at `born`. */
static GLAY_Result touch(GLAY_Counters * c, uint64_t born, GLAY_Error * error) {
  while (c->low_count && c->low[c->low_count - 1].born >= born) {
    c->low_count--;
  }
  GROW(c, low, low_count, low_cap);
  c->low[c->low_count].at = ++c->touches;
  c->low[c->low_count++].born = born;
  return GLAY_OK;
}

/* A touch of counter `inst`, whose value is moved or read. */
static GLAY_Result reached(GLAY_Counters * c, size_t inst, GLAY_Error * error) {
  const Instance * in = &c->inst[inst];
  c->lost = c->lost || in->unknown;
  if (in->owner) {
    glay__box_set_exported(in->owner); /* what is in that element is read after it */
  }
  return touch(c, in->born, error);
}

/* The innermost counter of a name in scope, as an index into the scope stack; SIZE_MAX for none. */
static size_t innermost(const GLAY_Counters * c, const char * name, size_t length) {
  for (size_t i = c->scope_count; i-- > 0;) {
    const Instance * in = &c->inst[c->scope[i].inst];
    if (in->name_length == length && (length == 0 || memcmp(in->name, name, length) == 0)) {
      return i;
    }
  }
  return SIZE_MAX;
}

/* Whether counter `inst` is from outside the innermost style-contained element whose subtree the current element or
   pseudo-element is in (CSS Containment 2, 3.4). The scoping element itself is not in it: "the scoping element itself is
   counted as "outside" the tree, like the rest of the document, and the effects of the property on that element are
   unaffected by scoping"; its subtree starts at the depth after its own. */
static bool from_outside(const GLAY_Counters * c, size_t inst) {
  for (size_t b = c->bound_count; b-- > 0;) {
    if (c->bounds[b].depth < c->depth) {
      return c->inst[inst].born <= c->bounds[b].births;
    }
  }
  return false;
}

/* Lists 3, 4.4.2, instantiate a counter, at the current depth. */
static GLAY_Result instantiate(GLAY_Counters * c, const char * name, size_t length, bool reversed, bool has_initial,
    int64_t initial, size_t * out, GLAY_Error * error) {
  size_t i = innermost(c, name, length);
  if (i != SIZE_MAX && c->scope[i].depth == c->depth && !from_outside(c, c->scope[i].inst)) {
    /* Created by the element itself or by a preceding sibling: the new counter replaces it. A counter from outside a
       style-contained element is not replaced by one inside it, which ends with it (glay__counters_close()). */
    c->inst[c->scope[i].inst].to = c->seq;
    memmove(&c->scope[i], &c->scope[i + 1], (c->scope_count - i - 1) * sizeof *c->scope);
    c->scope_count--;
  }
  GROW(c, inst, inst_count, inst_cap);
  GROW(c, scope, scope_count, scope_cap);
  c->inst[c->inst_count].name = name;
  c->inst[c->inst_count].name_length = length;
  c->inst[c->inst_count].reversed = reversed;
  c->inst[c->inst_count].has_initial = has_initial;
  c->inst[c->inst_count].initial = has_initial ? clamp32(initial) : 0;
  c->inst[c->inst_count].ops = 0;
  c->inst[c->inst_count].born = ++c->births;
  c->inst[c->inst_count].from = c->seq;
  c->inst[c->inst_count].to = 0;
  c->inst[c->inst_count].implicit = false;
  c->inst[c->inst_count].of = SIZE_MAX;
  c->inst[c->inst_count].of_ops = 0;
  c->inst[c->inst_count].now = c->inst[c->inst_count].initial;
  c->inst[c->inst_count].owner = NULL;
  c->inst[c->inst_count].unknown = false;
  c->scope[c->scope_count].inst = c->inst_count;
  c->scope[c->scope_count].depth = c->depth;
  c->scope[c->scope_count].closed = false;
  c->scope_count++;
  *out = c->inst_count++;
  return touch(c, c->births, error);
}

/* A counter of the name made because none is in scope. Content that does that for `list-item` (every list without a
   `counter-reset`) is like itself wherever there is none; for any other name it is taken to depend on what is outside. */
static GLAY_Result absent(GLAY_Counters * c, const char * name, size_t length, size_t * out, GLAY_Error * error) {
  GLAY_Result r = instantiate(c, name, length, false, true, 0, out, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (length == 9 && memcmp(name, "list-item", 9) == 0) {
    c->absent_items++;
    return GLAY_OK;
  }
  return touch(c, 0, error);
}

/* The innermost counter of a name, instantiated with 0 when there is none (4.4.2: counter-increment, counter-set,
   counter() and counters() instantiate one "when not otherwise present"). */
static GLAY_Result existing(GLAY_Counters * c, const char * name, size_t length, size_t * out, GLAY_Error * error) {
  size_t i = innermost(c, name, length);
  c->pages_read = c->pages_read || (length == 5 && memcmp(name, "pages", 5) == 0);
  if (i != SIZE_MAX) {
    *out = c->scope[i].inst;
    return GLAY_OK;
  }
  return absent(c, name, length, out, error);
}

/* Before `list-item` is moved, by an increment that is not zero or by a set: the one that is moved is the innermost that an
   ancestor or the element itself instantiated, where there is one, and those of preceding siblings nested in it end here. By
   Lists 3, 4.4.1 the counter of an `ol` that stands between the items of another would take over the numbering of the items after it; HTML numbers
   an item by its list owner, and both browsers do (csswg-drafts issues 5477 and 9076). */
static void leave_siblings(GLAY_Counters * c) {
  const char * name = "list-item";
  const size_t length = 9;
  for (size_t i = innermost(c, name, length); i != SIZE_MAX && c->scope[i].closed; i = innermost(c, name, length)) {
    bool owned = false;
    for (size_t k = 0; k < i && !owned; k++) {
      const Instance * in = &c->inst[c->scope[k].inst];
      owned = !c->scope[k].closed && name_is(in->name, in->name_length, name) && !from_outside(c, c->scope[k].inst);
    }
    if (!owned) {
      return;
    }
    memmove(&c->scope[i], &c->scope[i + 1], (c->scope_count - i - 1) * sizeof *c->scope);
    c->scope_count--;
  }
}

/* What counter-increment and counter-set act on (CSS Containment 2, 3.4): inside a style-contained element they are
   "scoped to the element's sub-tree and create a new counter", so a counter from outside it is not theirs, and one is
   instantiated as if there were none (marked, so that it ends with the element). */
static GLAY_Result scoped(GLAY_Counters * c, const char * name, size_t length, bool moved, size_t * out, GLAY_Error * error) {
  size_t i;
  GLAY_Result r;
  if (moved && name_is(name, length, "list-item")) {
    leave_siblings(c);
  }
  i = innermost(c, name, length);
  if (i != SIZE_MAX && !from_outside(c, c->scope[i].inst)) {
    *out = c->scope[i].inst;
    return GLAY_OK;
  }
  if ((r = absent(c, name, length, out, error)) != GLAY_OK) {
    return r;
  }
  c->inst[*out].implicit = true;
  return GLAY_OK;
}

/* "While 'counter-reset' and 'counter-increment' statements that set it are valid, they have no effect" (CSS Paged Media 3, "Page-based
   counters"). */
static bool is_total(const GLAY_Counters * c, const GMARK_CSS_Value * name) {
  return c->pages && name_is(name->text.data, name->text.length, "pages");
}

static GLAY_Result op(GLAY_Counters * c, size_t inst, bool set, int64_t amount, GLAY_Error * error) {
  GROW(c, ops, op_count, op_cap);
  c->ops[c->op_count].inst = inst;
  c->ops[c->op_count].seq = c->seq;
  c->ops[c->op_count].set = set;
  c->ops[c->op_count].amount = amount;
  c->inst[inst].now = counted(c->inst[inst].now, &c->ops[c->op_count]);
  c->op_count++;
  c->inst[inst].ops++;
  return reached(c, inst, error);
}

/* One item of a counter property: a name (for counter-reset, possibly in `reversed()`) and an optional integer. */
static GLAY_Result item(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** name, bool * reversed, bool * has_value,
    int64_t * value, GLAY_Error * error) {
  const GMARK_CSS_Value * first = v->kind == GMARK_CSS_VAL_LIST ? (v->child_count ? &v->children[0] : NULL) : v;
  *reversed = false;
  *has_value = false;
  *value = 0;
  if (first && first->kind == GMARK_CSS_VAL_FUNCTION && text_is(first, "reversed") && first->child_count == 1) {
    *reversed = true;
    first = &first->children[0];
  }
  if (!first || first->kind != GMARK_CSS_VAL_CUSTOM_IDENT || (v->kind == GMARK_CSS_VAL_LIST && v->child_count > 2)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a counter property item that is not a name and an integer", "counter");
  }
  *name = first;
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count == 2) {
    *has_value = true;
    return integer(&v->children[1], value, error);
  }
  return GLAY_OK;
}

/* The items of a computed counter property: none, or a list of items. */
static GLAY_Result items(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** list, size_t * count, GLAY_Error * error) {
  if (!v) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed value for a counter property", "counter");
  }
  if (glay__is_keyword(v, "none")) {
    *list = NULL;
    *count = 0;
    return GLAY_OK;
  }
  if (v->kind != GMARK_CSS_VAL_LIST) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a counter property that is neither none nor a list", "counter");
  }
  *list = v->children;
  *count = v->child_count;
  return GLAY_OK;
}

GLAY_Result glay__counters_named(const GMARK_CSS_Value * v, GLAY_CounterValueFn fn, void * user, GLAY_Error * error) {
  const GMARK_CSS_Value * list, * name;
  size_t count;
  bool reversed, has_value;
  int64_t value;
  GLAY_Result r = items(v, &list, &count, error);
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    if ((r = item(&list[i], &name, &reversed, &has_value, &value, error)) == GLAY_OK) {
      r = fn(user, name->text.data, name->text.length, value, error);
    }
  }
  return r;
}

static const char kNotes[] = "footnote"; /* the counter of footnotes */

void glay__counters_footnote(GLAY_Counters * c, const int64_t * start) {
  c->note = true;
  c->renumbered = start != NULL;
  c->note_start = start ? *start : 0;
}

void glay__counters_footnotes(GLAY_Counters * c) {
  c->notes = true;
}

/* Lists 3, 4: instantiate (counter-reset), increment (counter-increment, and a list item's implicit list-item, 4.5),
   set (counter-set), in that order. */
static GLAY_Result apply(GLAY_Counters * c, const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    bool list_item, GLAY_Error * error) {
  const GMARK_CSS_Value * list, * name;
  size_t count, inst;
  bool reversed, has_value, explicit_list_item = false;
  int64_t value;
  const bool notes = c->notes, renumbered = c->note && c->renumbered;
  bool note = c->note, resets_notes = false;
  GLAY_Result r;
  c->seq++;
  c->note = c->notes = false;
  if ((r = items(gmark_css_computed_root(style, props->counter_reset), &list, &count, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = item(&list[i], &name, &reversed, &has_value, &value, error)) != GLAY_OK) {
      return r;
    }
    if (is_total(c, name)) {
      continue;
    }
    resets_notes = resets_notes || name_is(name->text.data, name->text.length, kNotes);
    /* A reversed counter without an integer has no starting value yet; any other defaults to 0. Of several items with
       the same name only the last is honoured (4.1): each replaces the one before, which the element itself created. */
    if ((r = instantiate(c, name->text.data, name->text.length, reversed, has_value || !reversed, value, &inst, error)) !=
        GLAY_OK) {
      return r;
    }
  }
  if (notes && !resets_notes && (r = instantiate(c, kNotes, sizeof kNotes - 1, false, true, 0, &inst, error)) != GLAY_OK) {
    return r;
  }
  if (renumbered && ((r = scoped(c, kNotes, sizeof kNotes - 1, true, &inst, error)) != GLAY_OK || (r = op(c, inst, true, c->note_start, error)) != GLAY_OK)) {
    return r;
  }
  if ((r = items(gmark_css_computed_root(style, props->counter_increment), &list, &count, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = item(&list[i], &name, &reversed, &has_value, &value, error)) != GLAY_OK) {
      return r;
    }
    if (reversed) {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave counter-increment a reversed() name", "counter-increment");
    }
    if (is_total(c, name)) {
      continue;
    }
    explicit_list_item = explicit_list_item || name_is(name->text.data, name->text.length, "list-item");
    note = note && !name_is(name->text.data, name->text.length, kNotes);
    if ((r = scoped(c, name->text.data, name->text.length, !has_value || value != 0, &inst, error)) != GLAY_OK ||
        (r = op(c, inst, false, has_value ? value : 1, error)) != GLAY_OK) {
      return r;
    }
  }
  /* "The footnote counter is incremented" where an element becomes a footnote (CSS Generated Content for Paged Media 3, 2.2). */
  if (note && ((r = scoped(c, kNotes, sizeof kNotes - 1, true, &inst, error)) != GLAY_OK || (r = op(c, inst, false, 1, error)) != GLAY_OK)) {
    return r;
  }
  if (list_item && !explicit_list_item) {
    /* As if `list-item 1`, or `list-item -1` for a reversed counter, were appended to counter-increment. */
    if ((r = scoped(c, "list-item", 9, true, &inst, error)) != GLAY_OK ||
        (r = op(c, inst, false, c->inst[inst].reversed ? -1 : 1, error)) != GLAY_OK) {
      return r;
    }
  }
  if (c->implied && ((r = scoped(c, "page", 4, true, &inst, error)) != GLAY_OK || (r = op(c, inst, false, 1, error)) != GLAY_OK)) {
    return r;
  }
  if ((r = items(gmark_css_computed_root(style, props->counter_set), &list, &count, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = item(&list[i], &name, &reversed, &has_value, &value, error)) != GLAY_OK) {
      return r;
    }
    if (reversed) {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave counter-set a reversed() name", "counter-set");
    }
    if (is_total(c, name)) {
      continue;
    }
    if ((r = scoped(c, name->text.data, name->text.length, true, &inst, error)) != GLAY_OK ||
        (r = op(c, inst, true, has_value ? value : 0, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__counters_element(GLAY_Counters * c, const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    bool list_item, GLAY_Error * error) {
  if (style) {
    GLAY_Result r = apply(c, props, style, list_item, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (c->bound_count && c->bounds[c->bound_count - 1].depth == c->depth) {
    /* A style-contained element's subtree starts here: the counters its own properties made are outside it. */
    c->bounds[c->bound_count - 1].births = c->births;
  }
  c->depth++;
  return GLAY_OK;
}

GLAY_Result glay__counters_contain(GLAY_Counters * c, GLAY_Error * error) {
  GROW(c, bounds, bound_count, bound_cap);
  c->bounds[c->bound_count].depth = c->depth;
  c->bounds[c->bound_count].births = c->births;
  c->bounds[c->bound_count].quotes = c->quote_depth;
  c->bound_count++;
  return GLAY_OK;
}

void glay__counters_close(GLAY_Counters * c) {
  c->seq++;
  c->depth--;
  while (c->scope_count && c->scope[c->scope_count - 1].depth > c->depth) {
    c->inst[c->scope[--c->scope_count].inst].to = c->seq;
  }
  for (size_t i = c->scope_count; i-- > 0 && c->scope[i].depth == c->depth;) {
    c->scope[i].closed = true;
  }
  while (c->bound_count && c->bounds[c->bound_count - 1].depth >= c->depth) {
    /* The style-contained element closes: the counters its own counter-increment and counter-set created end with it
       (CSS Containment 2, 3.4), where one a counter-reset created would go on to its following siblings (Lists 3, 4.4.1). */
    uint64_t births = c->bounds[c->bound_count - 1].births;
    size_t kept = 0;
    for (size_t i = 0; i < c->scope_count; i++) {
      Instance * in = &c->inst[c->scope[i].inst];
      if (!(in->implicit && in->born > births)) {
        c->scope[kept++] = c->scope[i];
      }
      else {
        in->to = c->seq;
      }
    }
    c->scope_count = kept;
    /* The quotes inside it moved the depth for what is inside it only (CSS Containment 2, 3.4: "changes to the depth of
       quote nesting by these values inside the subtree do not affect the depth of quote nesting outside the subtree"). */
    c->quote_depth = c->bounds[c->bound_count - 1].quotes;
    c->bound_count--;
  }
}

/* ---- generated text ---- */

static GLAY_Result text_piece(GLAY_Counters * c, const char * text, size_t length, GLAY_Error * error) {
  GROW(c, pieces, piece_count, piece_cap);
  memset(&c->pieces[c->piece_count], 0, sizeof c->pieces[c->piece_count]);
  c->pieces[c->piece_count].text = text;
  c->pieces[c->piece_count].length = length;
  c->piece_count++;
  return GLAY_OK;
}

static GLAY_Result snap(GLAY_Counters * c, size_t inst, GLAY_Error * error) {
  GROW(c, snaps, snap_count, snap_cap);
  c->snaps[c->snap_count].inst = inst;
  c->snaps[c->snap_count].k = c->inst[inst].ops;
  c->snaps[c->snap_count].value = 0;
  c->snap_count++;
  return reached(c, inst, error);
}

/* The arguments of counter() and counters(), commas dropped: the name, the joining string (counters()), the style. */
void glay__content_arguments(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** out, size_t * count, size_t max) {
  for (size_t i = 0; i < v->child_count; i++) {
    const GMARK_CSS_Value * a = &v->children[i];
    if (a->kind == GMARK_CSS_VAL_LIST || a->kind == GMARK_CSS_VAL_BLOCK) {
      glay__content_arguments(a, out, count, max);
    }
    else if (a->kind != GMARK_CSS_VAL_TOKEN) {
      if (*count < max) {
        out[*count] = a;
      }
      (*count)++;
    }
  }
}

bool glay__counters_styles_read(const GLAY_Counters * c, uint64_t * version) {
  *version = c->styles_version;
  return c->styles_read;
}

/* Whether a symbol is an `<image>`. */
static bool image_symbol(const GMARK_CSS_Counter_Symbol * s) {
  return s->image;
}

/* Whether a counter style can put an image in its text: an `<image>` among its symbols or additive symbols (its base's,
   for an `extends` style), its prefix, suffix, pad symbol or negative sign, or a fallback style's, followed as
   gmark_css_counter_style_generate() would (to `decimal` on a loop, which has none). */
static bool has_image(const GMARK_CSS_Counter_Style * s) {
  const GMARK_CSS_Counter_Style * start = s;
  for (size_t step = 0; s && step < 4096; step++) {
    const GMARK_CSS_Counter_Style * sym = s->base ? s->base : s;
    if (image_symbol(&s->prefix) || image_symbol(&s->suffix) || image_symbol(&s->pad_symbol) ||
        image_symbol(&s->negative_prefix) || image_symbol(&s->negative_suffix)) {
      return true;
    }
    for (size_t i = 0; i < sym->symbol_count; i++) {
      if (image_symbol(&sym->symbols[i])) {
        return true;
      }
    }
    for (size_t i = 0; i < sym->additive_count; i++) {
      if (image_symbol(&sym->additive[i].symbol)) {
        return true;
      }
    }
    s = s->fallback_style;
    if (s == start) {
      break;
    }
  }
  return false;
}

/* The counter style a `<counter-style>` value denotes, for the property `property` of `holder` (CSS Counter Styles 3,
   9.1): `*out` NULL for `decimal` (an omitted style, the name `decimal`, which cannot be redefined, and a name that
   denotes none); the anonymous style of a `symbols()` value, kept until the next reset; or what the styled tree's
   `counter_style` answers for any other name, in the tree scope of the declaration that wrote it. A style that can put
   an image in the text needs the context's `image`, as an image in the content does, and is refused by name without
   it: `*out` is then not set and `*refused` is. */
static GLAY_Result counter_style(GLAY_Counters * c, const GLAY_GenContent * g, const GMARK_CSS_Value * v,
    const GMARK_CSS_Computed_Style * holder, GMARK_CSS_Property_Id property, const char * field,
    const GMARK_CSS_Counter_Style ** out, bool * refused, GLAY_Error * error) {
  const GMARK_CSS_Counter_Style * style = NULL;
  *out = NULL;
  *refused = false;
  if (!v) {
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_FUNCTION && text_is(v, "symbols")) {
    GMARK_CSS_Counter_Style * made = NULL;
    GMARK_CSS_Status st;
    GROW(c, owned, owned_count, owned_cap);
    st = gmark_css_counter_style_from_symbols(v, c->a, &made);
    if (st == GMARK_CSS_E_OOM) {
      return fail(error, GLAY_ERR_OOM, "Out of memory making the counter style of a symbols() value", NULL);
    }
    if (st != GMARK_CSS_OK || !made) {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave a symbols() value it makes no counter style of", field);
    }
    c->owned[c->owned_count++] = made;
    style = made;
  }
  else if ((v->kind == GMARK_CSS_VAL_CUSTOM_IDENT || v->kind == GMARK_CSS_VAL_KEYWORD) && v->text.data) {
    uint64_t version = 0;
    GLAY_Result r;
    if (text_is(v, "decimal")) {
      return GLAY_OK;
    }
    if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_COUNTER_STYLE)) {
      return fail(error, GLAY_ERR_UNSUPPORTED, "A counter style other than decimal is named, and the styled tree has no counter_style",
          "counter_style");
    }
    if ((r = c->tree->counter_style(c->tree->user, v->text.data, v->text.length, gmark_css_computed_declaration_context(holder, property),
             &style, &version, error)) != GLAY_OK) {
      return r;
    }
    c->styles_read = true;
    c->styles_version = version;
  }
  else {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a counter style that is neither a name nor symbols()", field);
  }
  if (style && has_image(style)) {
    /* "Images are rendered as inline replaced elements" (CSS Counter Styles 3, symbols): which ones, and where, the
       value says, which is known at the end of the walk. The pseudo-element's text goes into text runs, so that one
       can be split there. */
    if (!g->image) {
      *refused = true;
      return g->refuse(g->user, g->node, g->pseudo,
          "generated content: a counter style with an image symbol, with no image callback in the styled tree", "-", error);
    }
    c->symbol_images = true;
  }
  *out = style;
  return GLAY_OK;
}

/* counter() or counters(): instantiate the counter if there is none, and read it (Lists 3, 4.6). */
const GMARK_CSS_Value * glay__content_counter(const GMARK_CSS_Value * v) {
  const GLAY_ContentFunction fn = glay__content_function(v);
  const GMARK_CSS_Value * args[3] = {NULL, NULL, NULL};
  size_t count = 0;
  if (fn == GLAY_CONTENT_FN_COUNTER || fn == GLAY_CONTENT_FN_COUNTERS) {
    glay__content_arguments(v, args, &count, 3);
  }
  return count && args[0]->kind == GMARK_CSS_VAL_CUSTOM_IDENT ? args[0] : NULL;
}

static GLAY_Result counter_function(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g,
    const GMARK_CSS_Value * v, bool plural, GLAY_Error * error) {
  const GMARK_CSS_Value * args[3] = {NULL, NULL, NULL};
  size_t count = 0, inst, first = c->snap_count;
  const GMARK_CSS_Value * name, * sep = NULL, * style;
  const GMARK_CSS_Counter_Style * cs = NULL;
  bool refused = false;
  GLAY_Result r;
  glay__content_arguments(v, args, &count, 3);
  if (count < (plural ? 2u : 1u) || count > (plural ? 3u : 2u) || args[0]->kind != GMARK_CSS_VAL_CUSTOM_IDENT ||
      (plural && args[1]->kind != GMARK_CSS_VAL_STRING)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a counter function whose arguments are not a name, a string and a style",
        "content");
  }
  name = args[0];
  if (plural) {
    sep = args[1];
  }
  style = count == (plural ? 3u : 2u) ? args[count - 1] : NULL;
  if ((r = existing(c, name->text.data, name->text.length, &inst, error)) != GLAY_OK) {
    return r;
  }
  /* Inside a style-contained element it may be a counter from outside it: "the counter() and counters() value of the
     content property is not itself scoped, and can refer to counters established outside of the subtree" (CSS
     Containment 2, 3.4), whose value there is what the operations outside it made, since those inside act on counters of
     their own (scoped()). The style is the declaration's: a name is looked up in the tree scope of the `content` that wrote it. */
  if ((r = counter_style(c, g, style, g->style, g->list ? props->string_set : props->content, "content", &cs, &refused, error)) != GLAY_OK || refused) {
    return r;
  }
  if (plural) {
    /* Every counter of the name in scope, outermost first. (One that comes into scope round this content later is read
       here too, so no box with this in it counts with its own counters alone.) */
    if ((r = touch(c, 0, error)) != GLAY_OK) {
      return r;
    }
    for (size_t i = 0; i < c->scope_count; i++) {
      const Instance * in = &c->inst[c->scope[i].inst];
      if (in->name_length == name->text.length && (in->name_length == 0 || memcmp(in->name, name->text.data, in->name_length) == 0) &&
          (r = snap(c, c->scope[i].inst, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  else if ((r = snap(c, inst, error)) != GLAY_OK) {
    return r;
  }
  GROW(c, pieces, piece_count, piece_cap);
  memset(&c->pieces[c->piece_count], 0, sizeof c->pieces[c->piece_count]);
  c->pieces[c->piece_count].kind = PIECE_COUNTERS;
  c->pieces[c->piece_count].text = sep ? sep->text.data : NULL;
  c->pieces[c->piece_count].length = sep ? sep->text.length : 0;
  c->pieces[c->piece_count].snap = first;
  c->pieces[c->piece_count].snaps = c->snap_count - first;
  c->pieces[c->piece_count].style = cs;
  c->pieces[c->piece_count].flow = gmark_css_computed_flow(g->style);
  c->piece_count++;
  return GLAY_OK;
}

/* target-counter(), target-counters() and target-text() (CSS Generated Content 3, "Cross references"): what is where the link leads. A link that
   leads nowhere is an error whose handling the specification leaves open, and shows nothing. */
static GLAY_Result target_function(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g, const GMARK_CSS_Value * v, GLAY_Error * error) {
  const bool plural = glay__is_function(v, "target-counters");
  const GMARK_CSS_Value * args[4] = {NULL, NULL, NULL, NULL};
  const GMARK_CSS_Counter_Style * cs = NULL;
  const size_t least = plural ? 3 : 2;
  size_t count = 0, values, first = c->snap_count;
  bool refused = false;
  GLAY_RefValue got;
  GLAY_Result r;
  if (!c->refs) {
    return GLAY_OK;
  }
  if ((r = c->refs(c->refs_user, g, v, &got, error)) != GLAY_OK || !got.found) {
    return r;
  }
  if (glay__is_function(v, "target-text")) {
    return text_piece(c, got.text, got.count, error);
  }
  glay__content_arguments(v, args, &count, 4);
  if (count < least || count > least + 1 || (plural && args[2]->kind != GMARK_CSS_VAL_STRING)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a cross-reference whose arguments are not a link, a name, a string and a style", "content");
  }
  if ((r = counter_style(c, g, count > least ? args[least] : NULL, g->style, g->list ? props->string_set : props->content, "content", &cs, &refused, error)) != GLAY_OK || refused) {
    return r;
  }
  /* With no counter of the name there it is as counter() is: 0. */
  values = plural && got.count ? got.count : 1;
  for (size_t i = 0; i < values; i++) {
    GROW(c, snaps, snap_count, snap_cap);
    c->snaps[c->snap_count].inst = SNAP_VALUE;
    c->snaps[c->snap_count].k = 0;
    c->snaps[c->snap_count++].value = got.count ? got.values[got.count - values + i] : 0;
  }
  GROW(c, pieces, piece_count, piece_cap);
  memset(&c->pieces[c->piece_count], 0, sizeof c->pieces[c->piece_count]);
  c->pieces[c->piece_count].kind = PIECE_COUNTERS;
  c->pieces[c->piece_count].text = plural ? args[2]->text.data : NULL;
  c->pieces[c->piece_count].length = plural ? args[2]->text.length : 0;
  c->pieces[c->piece_count].snap = first;
  c->pieces[c->piece_count].snaps = values;
  c->pieces[c->piece_count].style = cs;
  c->pieces[c->piece_count].flow = gmark_css_computed_flow(g->style);
  c->piece_count++;
  return GLAY_OK;
}

/* A <symbolic-glyph> in `content` (CSS Generated Content 3, 2): the predefined symbolic counter style of the name,
   without its prefix or suffix. Only the predefined styles are allowed and none of them can be replaced, so the name is
   never looked up in a tree scope. They are cyclic with one symbol, so any value gives it. */
static GLAY_Result glyph(GLAY_Counters * c, const GLAY_GenContent * g, const GMARK_CSS_Value * v, GLAY_Error * error) {
  const GMARK_CSS_Counter_Style * s = gmark_css_counter_style_predefined(v->text.data, v->text.length);
  if (!s) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a <symbolic-glyph> that names no predefined counter style", "content");
  }
  GROW(c, pieces, piece_count, piece_cap);
  memset(&c->pieces[c->piece_count], 0, sizeof c->pieces[c->piece_count]);
  c->pieces[c->piece_count].kind = PIECE_GLYPH;
  c->pieces[c->piece_count].style = s;
  c->pieces[c->piece_count].flow = gmark_css_computed_flow(g->style);
  c->piece_count++;
  return GLAY_OK;
}

/* open-quote, close-quote, no-open-quote and no-close-quote (Generated Content 3, 4.2). */
static GLAY_Result quote(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g, bool open, bool mark,
    GLAY_Error * error) {
  const GMARK_CSS_Value * quotes;
  uint64_t depth;
  GLAY_Result r = touch(c, UINT64_MAX, error);
  if (r != GLAY_OK) {
    return r;
  }
  c->quotes++;
  if (open) {
    depth = c->quote_depth++;
  }
  else if (c->quote_depth == 0) {
    /* One that would make the depth negative is ignored: no mark, and the depth stays at 0. */
    return GLAY_OK;
  }
  else {
    depth = --c->quote_depth;
  }
  if (!mark) {
    return GLAY_OK;
  }
  /* Under style containment the depth started where its context put it and goes back there after the element
     (glay__counters_close()), so a mark inside reads the depth as it is. */
  quotes = gmark_css_computed_root(g->style, props->quotes);
  if (!quotes) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed quotes", "quotes");
  }
  if (glay__is_keyword(quotes, "none")) {
    return GLAY_OK;
  }
  if (glay__is_keyword(quotes, "auto")) {
    /* "A typographically appropriate quotation mark system is automatically chosen by the UA based on the content
       language of the parent (or, if there is no parent, of the element itself)" (Generated Content 3, `quotes`). The
       property applies to elements, and the element here is the one whose content or pseudo-element holds the mark
       (`g->node`, that of a ::before::marker included): its parent's language, so that a `<q lang=fr>` in German text
       is quoted as German is (the change the draft lists for issue 5478, "rather than the content language of the
       element itself", which reading the parent as the ::before's would undo). The marks are CLDR's for that language
       (glay__quotes_for_language(): the root locale's when the language is not known); its first pair at depth 0, its
       alternate pair deeper, as the last pair repeats. */
    GLAY_Lang lang = {NULL, 0};
    const GLAY_QuoteMarks * marks;
    const char * mark_text;
    if (glay_styled_tree_has(c->tree, GLAY_STYLED_CB_LANG)) {
      GLAY_Node parent = c->tree->parent(c->tree->user, g->node);
      lang = glay__lang_of(c->langs, c->tree, parent ? parent : g->node);
    }
    marks = glay__quotes_for_language(lang.tag, lang.length);
    mark_text = open ? marks->open[depth ? 1 : 0] : marks->close[depth ? 1 : 0];
    return text_piece(c, mark_text, strlen(mark_text), error);
  }
  if (quotes->kind != GMARK_CSS_VAL_LIST || quotes->child_count == 0) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave quotes that are neither a keyword nor pairs of strings", "quotes");
  }
  {
    /* Deeper than the pairs given: the last pair repeats. */
    const GMARK_CSS_Value * pair = &quotes->children[depth < quotes->child_count ? depth : quotes->child_count - 1];
    const GMARK_CSS_Value * s;
    if (pair->kind != GMARK_CSS_VAL_LIST || pair->child_count != 2) {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave a quotes item that is not a pair of strings", "quotes");
    }
    s = &pair->children[open ? 0 : 1];
    if (s->kind != GMARK_CSS_VAL_STRING) {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave a quotation mark that is not a string", "quotes");
    }
    return text_piece(c, s->text.data, s->text.length, error);
  }
}

/* A list item's marker string from its list-style-type (Lists 3, 3.4). */
static GLAY_Result marker_string(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g,
    GLAY_Error * error) {
  const GMARK_CSS_Value * type = gmark_css_computed_root(g->originating, props->list_style_type);
  const GMARK_CSS_Counter_Style * cs = NULL;
  bool refused = false;
  size_t inst;
  GLAY_Result r;
  if (!type) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed list-style-type", "list-style-type");
  }
  if (type->kind == GMARK_CSS_VAL_STRING) {
    return text_piece(c, type->text.data, type->text.length, error);
  }
  if (glay__is_keyword(type, "none")) {
    return GLAY_OK;
  }
  /* A <counter-style>: the list-item counter in it, after its prefix and before its suffix, both the style's own and
     never a fallback's (CSS Lists 3, 3.4; Counter Styles 3). A list item has incremented its list-item counter, so
     there is one. The name is the list item's `list-style-type`, looked up in the tree scope that wrote it. */
  if ((r = counter_style(c, g, type, g->originating, props->list_style_type, "list-style-type", &cs, &refused, error)) != GLAY_OK ||
      refused) {
    return r;
  }
  if ((r = existing(c, "list-item", 9, &inst, error)) != GLAY_OK) {
    return r;
  }
  if ((r = snap(c, inst, error)) != GLAY_OK) {
    return r;
  }
  GROW(c, pieces, piece_count, piece_cap);
  memset(&c->pieces[c->piece_count], 0, sizeof c->pieces[c->piece_count]);
  c->pieces[c->piece_count].kind = PIECE_MARKER;
  c->pieces[c->piece_count].snap = c->snap_count - 1;
  c->pieces[c->piece_count].snaps = 1;
  c->pieces[c->piece_count].style = cs;
  c->pieces[c->piece_count].flow = gmark_css_computed_flow(g->style);
  c->piece_count++;
  return GLAY_OK;
}

bool glay__marker_generates(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * marker,
    const GMARK_CSS_Computed_Style * originating) {
  const GMARK_CSS_Value * content = gmark_css_computed_root(marker, props->content);
  if (!content || glay__is_keyword(content, "none")) {
    return false;
  }
  if (!glay__is_keyword(content, "normal")) {
    return true;
  }
  /* Lists 3, 3.2: a marker image, or a marker string; otherwise no box. */
  return !glay__is_keyword(gmark_css_computed_root(originating, props->list_style_image), "none") ||
         !glay__is_keyword(gmark_css_computed_root(originating, props->list_style_type), "none");
}

/* Close the text since `*start` as a text run of its own (a target), when there is any: content with images in it. */
static GLAY_Result flush_segment(GLAY_Counters * c, const GLAY_GenContent * g, size_t * start, GLAY_Error * error) {
  GLAY_Box * box = NULL;
  GLAY_Result r;
  if (g->items) {
    size_t i = *start;
    while (i < c->piece_count && c->pieces[i].kind == PIECE_TEXT && !c->pieces[i].length) {
      i++;
    }
    if (i == c->piece_count) {
      *start = i; /* empty strings: no text sequence (CSS Display 4, 1.1), so no item */
    }
  }
  if (c->piece_count == *start) {
    return GLAY_OK;
  }
  if ((r = g->segment(g->user, &box, error)) != GLAY_OK) {
    return r;
  }
  GROW(c, targets, target_count, target_cap);
  c->targets[c->target_count].box = box;
  c->targets[c->target_count].piece = *start;
  c->targets[c->target_count].pieces = c->piece_count - *start;
  c->target_count++;
  *start = c->piece_count;
  return GLAY_OK;
}

/* An image in the content (`marker`: a marker image): an anonymous inline replaced element after the text so far, which
   is closed first. `*made` false when the context made none (an invalid image, CSS Images 3, 2.2: skipped, and a marker
   then has its string). Without the context's `image`, refused by name: only the caller can say what it measures. */
static GLAY_Result content_image(GLAY_Counters * c, const GLAY_GenContent * g, const GMARK_CSS_Value * v, bool marker,
    size_t * start, bool * made, GLAY_Error * error) {
  GLAY_Result r;
  *made = false;
  if (!g->image) {
    return g->refuse(g->user, g->node, g->pseudo,
        marker ? "list-style-image: an image, with no image callback in the styled tree"
               : "generated content: an image, with no image callback in the styled tree",
        "-", error);
  }
  if (!g->box && g->said) {
    return g->image(g->user, v, marker, made, error); /* (only whether it is one) */
  }
  if (!g->box) {
    return GLAY_OK; /* no box to put it in: its text cannot be set, which is refused where the box is */
  }
  if ((r = flush_segment(c, g, start, error)) != GLAY_OK) {
    return r;
  }
  return g->image(g->user, v, marker, made, error);
}

/* leader() (CSS Generated Content 3, 2.2 and leaders): a box of its own after the text so far, which is closed first.
   "dotted" is leader("."), "solid" leader("_") and "space" leader(" "). */
static GLAY_Result content_leader(GLAY_Counters * c, const GLAY_GenContent * g, const GMARK_CSS_Value * v, size_t * start,
    bool * made, GLAY_Error * error) {
  const GMARK_CSS_Value * args[1] = {NULL};
  size_t count = 0, length;
  const char * text;
  GLAY_Result r;
  *made = false;
  glay__content_arguments(v, args, &count, 1);
  if (count != 1) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a leader() without one argument", "content");
  }
  if (args[0]->kind == GMARK_CSS_VAL_STRING) {
    text = args[0]->text.data;
    length = args[0]->text.length;
  }
  else {
    text = text_is(args[0], "dotted") ? "." : text_is(args[0], "solid") ? "_" : text_is(args[0], "space") ? " " : NULL;
    if (!text) {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave a leader() of a type layout does not know", "content");
    }
    length = 1;
  }
  if (!g->box) {
    return GLAY_OK; /* as an image: no box to put it in */
  }
  if ((r = flush_segment(c, g, start, error)) != GLAY_OK) {
    return r;
  }
  return g->leader(g->user, text, length, made, error);
}

const GMARK_CSS_Value * glay__content_replacement(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->content);
  const GMARK_CSS_Value * list = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count ? &v->children[0] : NULL;
  const GMARK_CSS_Value * first = list;
  if (list && list->kind == GMARK_CSS_VAL_LIST) {
    first = list->child_count == 1 ? &list->children[0] : NULL;
  }
  if (first && (first->kind == GMARK_CSS_VAL_URL || glay__content_function(first) == GLAY_CONTENT_FN_IMAGE)) {
    return first;
  }
  return NULL;
}

/* string(), content(): what `g->named` says, which outlives the text. */
static GLAY_Result named(GLAY_Counters * c, const GLAY_GenContent * g, const GMARK_CSS_Value * v, GLAY_Error * error) {
  const char * text = "";
  size_t length = 0;
  GLAY_Result r = g->named(g->named_user, v, &text, &length, error);
  return r == GLAY_OK ? text_piece(c, text, length, error) : r;
}

/* One item of a content list. */
static GLAY_Result content_item(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g, const GMARK_CSS_Value * v,
    size_t * start, bool * images, GLAY_Error * error) {
  bool made = false;
  GLAY_Result r = GLAY_OK;
  if (v->kind == GMARK_CSS_VAL_STRING) {
    r = text_piece(c, v->text.data, v->text.length, error);
  }
  else if (v->kind == GMARK_CSS_VAL_KEYWORD) {
    if (text_is(v, "open-quote") || text_is(v, "no-open-quote")) {
      r = quote(c, props, g, true, text_is(v, "open-quote"), error);
    }
    else if (text_is(v, "close-quote") || text_is(v, "no-close-quote")) {
      r = quote(c, props, g, false, text_is(v, "close-quote"), error);
    }
    else if (text_is(v, "contents")) {
      if (g->list) {
        return named(c, g, v, error); /* content(), of string-set */
      }
      /* Generated Content 3, 3: the element's contents, unless an earlier user took them. The element is always
         that user: its own content computes to `contents` (normal), behaves as normal (none), or has no effect (a
         content list); and one replaced by an image has no ::before or ::after. So here it is nothing. (The
         section's example, which moves an element's contents into its ::after when the element's content is none,
         contradicts the definition of none; the definition is followed.) */
    }
    else if (text_is(v, "disc") || text_is(v, "circle") || text_is(v, "square") || text_is(v, "disclosure-open") ||
             text_is(v, "disclosure-closed")) {
      r = glyph(c, g, v, error);
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup gave a content keyword layout does not know", "content");
    }
  }
  else if (v->kind == GMARK_CSS_VAL_FUNCTION) {
    switch (glay__content_function(v)) {
    case GLAY_CONTENT_FN_COUNTER:
      r = counter_function(c, props, g, v, false, error);
      break;
    case GLAY_CONTENT_FN_COUNTERS:
      r = counter_function(c, props, g, v, true, error);
      break;
    case GLAY_CONTENT_FN_TARGET:
      r = target_function(c, props, g, v, error);
      break;
    case GLAY_CONTENT_FN_NAMED_STRING:
      /* string() reads a named string as of a page (string-set), and content() is string-set's own. (Without `named` the content shows nothing.) */
      r = g->named ? named(c, g, v, error) : GLAY_OK;
      break;
    case GLAY_CONTENT_FN_LEADER:
      r = content_leader(c, g, v, start, &made, error);
      *images = *images || made; /* (the text goes to runs, as round an image) */
      break;
    case GLAY_CONTENT_FN_RUNNING:
      break; /* "can only be used in page margin boxes", where it is no text (page_margin.c) */
    case GLAY_CONTENT_FN_IMAGE:
      r = content_image(c, g, v, false, start, &made, error);
      *images = *images || made;
      break;
    default:
      return fail(error, GLAY_ERR_INTERNAL, "markup gave a content function layout does not know", "content");
    }
  }
  else if (v->kind == GMARK_CSS_VAL_URL) {
    r = content_image(c, g, v, false, start, &made, error);
    *images = *images || made;
  }
  else {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a content item of a kind that is not one", "content");
  }
  return r;
}

GLAY_Result glay__counters_pseudo(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g, bool * nonempty,
    GLAY_Error * error) {
  const GMARK_CSS_Value * content = gmark_css_computed_root(g->style, props->content);
  size_t first = c->piece_count, start = c->piece_count, runs = c->target_count;
  bool images = false, made = false;
  GLAY_Result r;
  *nonempty = false;
  c->symbol_images = false;
  if (!content) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed content for a pseudo-element", "content");
  }
  if (g->pseudo == GLAY_PSEUDO_BACKDROP) {
    /* CSS Positioned Layout 4: its `content` decides only whether it has a box, which is empty; it is no tree-abiding
       pseudo-element, so neither content nor counter properties apply to it (CSS Generated Content 3, CSS Lists 3).
       Both pinned browsers render no content there. */
    return GLAY_OK;
  }
  if (g->applies) {
    if ((r = apply(c, props, g->style, g->list_item, error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    c->seq++;
  }
  if (g->replaced) {
    return GLAY_OK;
  }
  if (glay__content_function(content) == GLAY_CONTENT_FN_RUNNING || glay__is_keyword(content, "none")) {
    return GLAY_OK; /* no text: a pseudo-element with `none` has a box only where it is a region (CSS Regions 1) */
  }
  if (glay__is_keyword(content, "normal")) {
    /* A marker's (Lists 3, 3.2): its image, else its string. */
    const GMARK_CSS_Value * image = gmark_css_computed_root(g->originating, props->list_style_image);
    if (!image) {
      return fail(error, GLAY_ERR_INTERNAL, "markup has no computed list-style-image", "list-style-image");
    }
    if (!glay__is_keyword(image, "none")) {
      /* A marker image: an anonymous inline replaced element followed by a single space, in place of the marker string;
         an invalid one leaves the marker its string (CSS Lists 3, 3.2 and 3.3). */
      if ((r = content_image(c, g, glay__value_single(image), true, &start, &made, error)) != GLAY_OK) {
        return r;
      }
      images = images || made;
    }
    if (made) {
      if ((r = text_piece(c, " ", 1, error)) != GLAY_OK) {
        return r;
      }
    }
    else if ((r = marker_string(c, props, g, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (content->kind != GMARK_CSS_VAL_LIST || content->child_count == 0) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a computed content that is not a content list", "content");
  }
  else {
    /* The content list, then an optional alternative text after a slash, which is for accessibility and never
       rendered (Generated Content 3, 2.1). */
    const GMARK_CSS_Value * list = &content->children[0];
    for (size_t i = 0, n = list->kind == GMARK_CSS_VAL_LIST ? list->child_count : 1; i < n; i++) {
      const GMARK_CSS_Value * v = list->kind == GMARK_CSS_VAL_LIST ? &list->children[i] : list;
      if ((r = content_item(c, props, g, v, &start, &images, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  *nonempty = images;
  for (size_t i = first; i < c->piece_count && !*nonempty; i++) {
    /* A counter's or a glyph's representation is taken to be text: decimal's is never empty, and another style's is
       empty only when its symbols are (an empty representation is still a representation). */
    *nonempty = c->pieces[i].kind != PIECE_TEXT || c->pieces[i].length > 0;
  }
  if (g->said) {
    GROW(c, targets, target_count, target_cap);
    memset(&c->targets[c->target_count], 0, sizeof c->targets[c->target_count]);
    c->targets[c->target_count].said = g->said;
    c->targets[c->target_count].piece = first;
    c->targets[c->target_count++].pieces = c->piece_count - first;
  }
  if (!g->box) {
    c->piece_count = g->said ? c->piece_count : first; /* its snapshots stay; nothing reads them */
    return GLAY_OK;
  }
  if (images || c->symbol_images || start != first || g->runs) {
    /* Text after the last image is a run of its own; the pseudo-element's box has none. A counter style's images are
       made after the run their text is in, at the end. */
    if ((r = flush_segment(c, g, &start, error)) != GLAY_OK) {
      return r;
    }
    for (size_t t = runs; t < c->target_count; t++) {
      c->targets[t].images = c->symbol_images;
    }
    return GLAY_OK;
  }
  GROW(c, targets, target_count, target_cap);
  c->targets[c->target_count].box = g->box;
  c->targets[c->target_count].piece = first;
  c->targets[c->target_count].pieces = c->piece_count - first;
  c->target_count++;
  return GLAY_OK;
}

/* ---- the end of the walk ---- */

/* Lists 3, 4.4.2: the starting value of a reversed counter instantiated without one, from the increments and sets of
   the elements in its scope, in order. `order` lists its operations. */
static int64_t computed_initial(const GLAY_Counters * c, const size_t * order, size_t count) {
  int64_t num = 0, last = 0;
  for (size_t i = 0; i < count;) {
    uint64_t seq = c->ops[order[i]].seq;
    int64_t increment = 0, set = 0;
    bool sets = false;
    for (; i < count && c->ops[order[i]].seq == seq; i++) {
      const Op * o = &c->ops[order[i]];
      if (o->set) {
        sets = true;
        set = o->amount; /* of several, the last takes effect */
      }
      else {
        increment = clamp32(increment + o->amount);
      }
    }
    if (-increment != 0) {
      last = -increment;
    }
    if (sets) {
      num = clamp32(num + set);
      break;
    }
    num = clamp32(num - increment);
  }
  return clamp32(num + last);
}

/* A status of markup's counter text calls, as a layout result. */
static GLAY_Result text_failed(GMARK_CSS_Status st, GLAY_Error * error) {
  if (st == GMARK_CSS_E_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory writing generated text", NULL);
  }
  return fail(error, GLAY_ERR_INTERNAL, "markup refused to generate the text of a counter", "content");
}

/* Where piece_text() takes a snapshot's value: at the end, every counter's values (counter i's after k operations at
   values[offset[i] + i + k]); during the walk (`offset` NULL), the operations so far replayed from the counter's
   starting value, its own or one an earlier generation computed (`known`). */
typedef struct Values {
  const size_t * offset;
  const int64_t * values;
} Values;

/* A snapshot's value during the walk, or false when it is a reversed counter's whose starting value is computed from
   operations still to come (Lists 3, 4.4.2) and no earlier generation gave it. */
static bool value_now(const GLAY_Counters * c, const Snap * sn, int64_t * out) {
  const Instance * in;
  int64_t v;
  size_t k = 0;
  if (sn->inst == SNAP_VALUE) {
    *out = sn->value;
    return true;
  }
  in = &c->inst[sn->inst];
  if (in->of != SIZE_MAX) {
    /* (That one stands for none itself but in fragment boxes in fragment boxes, so this is as deep as they are.) */
    const Snap of = {in->of, in->of_ops, 0};
    if (!value_now(c, &of, &v)) {
      return false;
    }
  }
  else if (in->has_initial) {
    v = in->initial;
  }
  else if (sn->inst < c->known_count) {
    v = c->known[sn->inst];
  }
  else {
    return false;
  }
  for (size_t i = 0; i < c->op_count && k < sn->k; i++) {
    if (c->ops[i].inst == sn->inst) {
      v = counted(v, &c->ops[i]);
      k++;
    }
  }
  *out = v;
  return true;
}

static int64_t value_of(const GLAY_Counters * c, const Values * vs, const Snap * sn) {
  int64_t v = 0;
  if (sn->inst == SNAP_VALUE) {
    return sn->value;
  }
  if (vs->offset) {
    return vs->values[vs->offset[sn->inst] + sn->inst + sn->k];
  }
  (void)value_now(c, sn, &v); /* known: glay__counters_settle() asked first */
  return v;
}

/* One piece of a box's text, appended to `out`, the counter values from `vs`. The style is the piece's own throughout:
   a marker's prefix and suffix are never a fallback style's (CSS Counter Styles 3, "generate a counter
   representation"). */
static GMARK_CSS_Status piece_text(const GLAY_Counters * c, const Piece * pc, const Values * vs, GMARK_CSS_Counter_Text * out) {
  GMARK_CSS_Counter_Options options;
  GMARK_CSS_Status st = GMARK_CSS_OK;
  memset(&options, 0, sizeof options);
  options.flow = pc->flow;
  switch (pc->kind) {
  case PIECE_TEXT:
    return pc->length ? gmark_css_counter_text_append(out, pc->text, pc->length) : GMARK_CSS_OK;
  case PIECE_GLYPH:
    return gmark_css_counter_style_generate(pc->style, 1, &options, out);
  case PIECE_MARKER:
    if ((st = gmark_css_counter_style_append_prefix(pc->style, out)) != GMARK_CSS_OK) {
      return st;
    }
    break;
  case PIECE_COUNTERS:
    break;
  }
  for (size_t s = 0; s < pc->snaps && st == GMARK_CSS_OK; s++) {
    const Snap * sn = &c->snaps[pc->snap + s];
    if (s && pc->length) {
      st = gmark_css_counter_text_append(out, pc->text, pc->length);
    }
    if (st == GMARK_CSS_OK) {
      st = gmark_css_counter_style_generate(pc->style, value_of(c, vs, sn), &options, out);
    }
  }
  if (st == GMARK_CSS_OK && pc->kind == PIECE_MARKER) {
    st = gmark_css_counter_style_append_suffix(pc->style, out);
  }
  return st;
}

/* The names of the counters, in memory of their own: glay__counters_at() reads them long after the walk. */
static GLAY_Result keep_names(GLAY_Counters * c, GLAY_Error * error) {
  size_t total = 0, at = 0;
  char * names;
  for (size_t i = 0; i < c->inst_count; i++) {
    total += c->inst[i].name_length;
  }
  if (!total) {
    return GLAY_OK;
  }
  if (!(names = (char *)c->a->malloc_fn(c->a->ctx, total))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory keeping the names of counters", NULL);
  }
  for (size_t i = 0; i < c->inst_count; i++) {
    if (c->inst[i].name_length) {
      memcpy(names + at, c->inst[i].name, c->inst[i].name_length);
    }
    c->inst[i].name = names + at;
    at += c->inst[i].name_length;
  }
  c->a->free_fn(c->a->ctx, c->names);
  c->names = names;
  return GLAY_OK;
}

/* The text of a target is `text`. */
static GLAY_Result target_set(GLAY_Counters * c, const Target * tg, const GMARK_CSS_Counter_Text * text, GLAY_CounterImagesFn images, void * user, GLAY_Error * error) {
  if (!tg->box) {
    if (!(tg->said->text = (char *)c->a->malloc_fn(c->a->ctx, text->length + 1))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping the text of a pseudo-element", NULL);
    }
    if (text->length) {
      memcpy(tg->said->text, text->data, text->length);
    }
    tg->said->text[text->length] = '\0';
    tg->said->length = text->length;
    return GLAY_OK;
  }
  if (text->image_count) {
    /* Every style that can make an image made its pseudo-element's text into runs (counter_style()). */
    return tg->images ? images(user, tg->box, text, error)
                      : fail(error, GLAY_ERR_INTERNAL, "A counter style made an image that its check did not find", "content");
  }
  return glay__box_set_text(tg->box, text->data ? text->data : "", text->length, error);
}

GLAY_Result glay__counters_finish(GLAY_Counters * c, GLAY_CounterImagesFn images, void * user, GLAY_Error * error) {
  const GLAY_Allocator * a = c->a;
  size_t * offset = NULL, * order = NULL, * fill = NULL;
  int64_t * values = NULL;
  GMARK_CSS_Counter_Text text;
  Values vs;
  GLAY_Result r = GLAY_OK;
  gmark_css_counter_text_init(&text, a);
  if (c->known && c->known_count != c->inst_count) {
    return fail(error, GLAY_ERR_INTERNAL, "Box generation instantiated other counters when it was done again", "content");
  }
  if (!c->unsure && (r = keep_names(c, error)) != GLAY_OK) {
    return r;
  }
  if (c->target_count == 0 && !c->unsure) {
    return GLAY_OK;
  }
  /* Each counter's operations in order (`order`, from `offset[i]`), and its value after each of them: counter i's value
     after k operations is values[offset[i] + i + k]. */
  if (c->inst_count > SIZE_MAX / sizeof *offset - 1 || c->op_count > SIZE_MAX / sizeof *order - 1 ||
      c->op_count > SIZE_MAX / sizeof *values - c->inst_count - 1) {
    return fail(error, GLAY_ERR_OOM, "Too many counters to resolve", NULL);
  }
  offset = (size_t *)a->calloc_fn(a->ctx, c->inst_count + 1, sizeof *offset);
  fill = (size_t *)a->calloc_fn(a->ctx, c->inst_count + 1, sizeof *fill);
  order = (size_t *)a->malloc_fn(a->ctx, (c->op_count + 1) * sizeof *order);
  values = (int64_t *)a->malloc_fn(a->ctx, (c->op_count + c->inst_count + 1) * sizeof *values);
  if (!offset || !fill || !order || !values) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory resolving counters", NULL);
    goto out;
  }
  for (size_t i = 0; i < c->inst_count; i++) {
    offset[i + 1] = offset[i] + c->inst[i].ops;
  }
  for (size_t i = 0; i < c->op_count; i++) {
    size_t in = c->ops[i].inst;
    order[offset[in] + fill[in]++] = i;
  }
  for (size_t i = 0; i < c->inst_count; i++) {
    const Instance * in = &c->inst[i];
    int64_t v = in->of != SIZE_MAX ? values[offset[in->of] + in->of + in->of_ops]
        : in->has_initial          ? in->initial : computed_initial(c, &order[offset[i]], in->ops);
    int64_t * out = &values[offset[i] + i];
    out[0] = v;
    for (size_t k = 0; k < in->ops; k++) {
      const Op * o = &c->ops[order[offset[i] + k]];
      v = counted(v, o);
      out[k + 1] = v;
    }
  }
  if (c->unsure) {
    /* Every counter's starting value, for the generation done again. */
    int64_t * known = (int64_t *)a->malloc_fn(a->ctx, (c->inst_count + 1) * sizeof *known);
    if (!known) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory resolving counters", NULL);
      goto out;
    }
    for (size_t i = 0; i < c->inst_count; i++) {
      known[i] = values[offset[i] + i];
    }
    a->free_fn(a->ctx, c->known);
    c->known = known;
    c->known_count = c->inst_count;
    c->again = true;
    goto out;
  }
  vs.offset = offset;
  vs.values = values;
  for (size_t t = 0; t < c->target_count && r == GLAY_OK; t++) {
    const Target * tg = &c->targets[t];
    gmark_css_counter_text_clear(&text);
    for (size_t p = tg->piece; p < tg->piece + tg->pieces && r == GLAY_OK; p++) {
      GMARK_CSS_Status st = piece_text(c, &c->pieces[p], &vs, &text);
      if (st != GMARK_CSS_OK) {
        r = text_failed(st, error);
      }
    }
    r = r != GLAY_OK ? r : target_set(c, tg, &text, images, user, error);
  }
out:
  a->free_fn(a->ctx, offset);
  a->free_fn(a->ctx, fill);
  a->free_fn(a->ctx, order);
  a->free_fn(a->ctx, values);
  gmark_css_counter_text_release(&text);
  return r;
}

GLAY_Result glay__counters_settle(GLAY_Counters * c, size_t from, GLAY_CounterImagesFn images, void * user, bool * known,
    GLAY_Error * error) {
  GMARK_CSS_Counter_Text text;
  Values vs;
  GLAY_Result r = GLAY_OK;
  *known = true;
  for (size_t t = from; t < c->target_count && *known; t++) {
    const Target * tg = &c->targets[t];
    for (size_t p = tg->piece; p < tg->piece + tg->pieces && *known; p++) {
      const Piece * pc = &c->pieces[p];
      for (size_t s = 0; s < pc->snaps && *known; s++) {
        int64_t v;
        *known = value_now(c, &c->snaps[pc->snap + s], &v);
      }
    }
  }
  if (!*known) {
    c->unsure = true;
    return GLAY_OK;
  }
  vs.offset = NULL;
  vs.values = NULL;
  gmark_css_counter_text_init(&text, c->a);
  for (size_t t = from; t < c->target_count && r == GLAY_OK; t++) {
    const Target * tg = &c->targets[t];
    gmark_css_counter_text_clear(&text);
    for (size_t p = tg->piece; p < tg->piece + tg->pieces && r == GLAY_OK; p++) {
      GMARK_CSS_Status st = piece_text(c, &c->pieces[p], &vs, &text);
      if (st != GMARK_CSS_OK) {
        r = text_failed(st, error);
      }
    }
    r = r != GLAY_OK ? r : target_set(c, tg, &text, images, user, error);
  }
  gmark_css_counter_text_release(&text);
  if (r == GLAY_OK) {
    c->target_count = from; /* set: the end of the walk does not set them again */
  }
  return r;
}

GLAY_Result glay__counters_text(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g, GMARK_CSS_Counter_Text * out,
    GLAY_Error * error) {
  const Values vs = {NULL, NULL};
  const size_t first = c->piece_count;
  size_t start = first;
  bool images = false;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < g->list_count; i++) {
    r = content_item(c, props, g, &g->list[i], &start, &images, error);
  }
  for (size_t p = first; r == GLAY_OK && p < c->piece_count; p++) {
    const GMARK_CSS_Status st = piece_text(c, &c->pieces[p], &vs, out);
    r = st == GMARK_CSS_OK ? GLAY_OK : text_failed(st, error);
  }
  c->piece_count = first;
  return r;
}

/* ---- pages (page_counters.c) ---- */

void glay__counters_begin(GLAY_Counters * c, const GLAY_StyledTree * tree, struct GLAY_LangTable * langs) {
  glay__counters_reset(c, tree, langs);
  c->pages = true;
  c->pages_read = false;
}

bool glay__counters_pages_read(const GLAY_Counters * c) {
  return c->pages_read;
}

GLAY_Result glay__counters_seed(GLAY_Counters * c, const char * name, size_t length, int64_t value, GLAY_Error * error) {
  size_t inst;
  GLAY_Result r = instantiate(c, name, length, false, true, value, &inst, error);
  c->depth++; /* the next is inside it, and does not take its place */
  return r;
}

GLAY_Result glay__counters_page(GLAY_Counters * c, const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  const GMARK_CSS_Value * list, * name;
  size_t count;
  bool reversed, has_value, named = false;
  int64_t value;
  GLAY_Result r;
  if ((r = items(gmark_css_computed_root(style, props->counter_increment), &list, &count, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = item(&list[i], &name, &reversed, &has_value, &value, error)) != GLAY_OK) {
      return r;
    }
    named = named || name_is(name->text.data, name->text.length, "page");
  }
  c->implied = !named; /* (apply() moves the clock on, so what it makes is told from what was seeded) */
  r = apply(c, props, style, false, error);
  c->implied = false;
  return r;
}

/* The operations of counter `inst` up to `at`, replayed from its starting value. */
static GLAY_Result replay(const GLAY_Counters * c, size_t inst, uint64_t at, size_t most, int64_t * out, GLAY_Error * error) {
  const Instance * in = &c->inst[inst];
  int64_t v = in->initial;
  if (in->of != SIZE_MAX) {
    const GLAY_Result r = replay(c, in->of, UINT64_MAX, in->of_ops, &v, error); /* (as deep as fragment boxes are in one another) */
    if (r != GLAY_OK) {
      return r;
    }
  }
  else if (!in->has_initial) {
    size_t * order = (size_t *)c->a->malloc_fn(c->a->ctx, (in->ops + 1) * sizeof *order), n = 0;
    if (!order) {
      return fail(error, GLAY_ERR_OOM, "Out of memory resolving counters", NULL);
    }
    for (size_t i = 0; i < c->op_count && n < in->ops; i++) {
      if (c->ops[i].inst == inst) {
        order[n++] = i;
      }
    }
    v = computed_initial(c, order, n);
    c->a->free_fn(c->a->ctx, order);
  }
  for (size_t i = 0; i < c->op_count && c->ops[i].seq <= at && most; i++) {
    if (c->ops[i].inst == inst) {
      most--;
      v = c->ops[i].set ? clamp32(c->ops[i].amount) : clamp32(v + c->ops[i].amount);
    }
  }
  *out = v;
  return GLAY_OK;
}

GLAY_Result glay__counters_at(const GLAY_Counters * c, uint64_t at, const char * name, size_t length, bool innermost_only, GLAY_CounterValueFn fn,
    void * user, GLAY_Error * error) {
  size_t last = SIZE_MAX;
  int64_t v = 0;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < c->inst_count && r == GLAY_OK; i++) {
    const Instance * in = &c->inst[i];
    if ((name && (in->name_length != length || (length && memcmp(in->name, name, length) != 0))) || in->from > at || (in->to && in->to <= at)) {
      continue;
    }
    bool stood_for = false;
    for (size_t k = i + 1; k < c->inst_count && !stood_for && c->forked; k++) {
      stood_for = c->inst[k].of == i && c->inst[k].from <= at && (!c->inst[k].to || c->inst[k].to > at);
    }
    if (stood_for) {
      continue;
    }
    last = i;
    if (!innermost_only && (r = replay(c, i, at, SIZE_MAX, &v, error)) == GLAY_OK) {
      r = fn(user, in->name, in->name_length, v, error);
    }
  }
  if (innermost_only && last != SIZE_MAX && (r = replay(c, last, at, SIZE_MAX, &v, error)) == GLAY_OK) {
    r = fn(user, name, length, v, error);
  }
  return r;
}

GLAY_Result glay__counters_values(const GLAY_Counters * c, bool seeds, GLAY_CounterValueFn fn, void * user, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < c->inst_count && r == GLAY_OK; i++) {
    const Instance * in = &c->inst[i];
    int64_t v = 0;
    if (seeds ? in->from != 0 : innermost(c, in->name, in->name_length) == SIZE_MAX || c->scope[innermost(c, in->name, in->name_length)].inst != i) {
      continue;
    }
    if ((r = replay(c, i, c->seq, SIZE_MAX, &v, error)) == GLAY_OK) {
      r = fn(user, in->name, in->name_length, v, error);
    }
  }
  return r;
}
