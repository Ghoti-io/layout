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
 */

#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "flow_internal.h"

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
} Instance;

typedef struct Op {
  size_t inst;
  uint64_t seq; /* the element or pseudo-element that did it */
  bool set;     /* a set, or an increment */
  int64_t amount;
} Op;

typedef struct Scope {
  size_t inst;
  size_t depth; /* the depth of the element that instantiated it */
} Scope;

typedef struct Snap {
  size_t inst;
  size_t k; /* the counter's value after its first `k` operations */
} Snap;

typedef struct Piece {
  bool counters;      /* the values of snapshots `snap` to `snap + snaps`, joined by the text; or the text alone */
  const char * text;
  size_t length;
  size_t snap, snaps;
} Piece;

typedef struct Target {
  GLAY_Box * box;
  size_t piece, pieces;
} Target;

struct GLAY_Counters {
  const GLAY_Allocator * a;
  size_t depth;        /* the depth the next element or pseudo-element is at */
  uint64_t seq;
  uint64_t quote_depth; /* CSS Generated Content 3, 4.2 */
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
};

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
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

void glay__counters_destroy(GLAY_Counters * c) {
  if (!c) {
    return;
  }
  c->a->free_fn(c->a->ctx, c->inst);
  c->a->free_fn(c->a->ctx, c->ops);
  c->a->free_fn(c->a->ctx, c->scope);
  c->a->free_fn(c->a->ctx, c->snaps);
  c->a->free_fn(c->a->ctx, c->pieces);
  c->a->free_fn(c->a->ctx, c->targets);
  c->a->free_fn(c->a->ctx, c);
}

void glay__counters_reset(GLAY_Counters * c) {
  c->depth = 0;
  c->seq = 0;
  c->quote_depth = 0;
  c->inst_count = c->op_count = c->scope_count = c->snap_count = c->piece_count = c->target_count = 0;
}

/* ---- values ---- */

static int64_t clamp32(int64_t v) {
  return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : v;
}

/* An `<integer>` of a computed counter property. */
static GLAY_Result integer(const GMARK_CSS_Value * v, int64_t * out, GLAY_Error * error) {
  double d;
  if (v->kind != GMARK_CSS_VAL_INTEGER && v->kind != GMARK_CSS_VAL_NUMBER) {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a counter value that is not an integer", "counter");
  }
  d = v->number;
  *out = d >= (double)INT32_MAX ? INT32_MAX : d <= (double)INT32_MIN ? INT32_MIN : (int64_t)d;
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
      "-webkit-repeating-radial-gradient", "-webkit-gradient", "-webkit-cross-fade", "light-dark"};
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

/* Lists 3, 4.4.2, instantiate a counter, at the current depth. */
static GLAY_Result instantiate(GLAY_Counters * c, const char * name, size_t length, bool reversed, bool has_initial,
    int64_t initial, size_t * out, GLAY_Error * error) {
  size_t i = innermost(c, name, length);
  if (i != SIZE_MAX && c->scope[i].depth == c->depth) {
    /* Created by the element itself or by a preceding sibling: the new counter replaces it. */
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
  c->scope[c->scope_count].inst = c->inst_count;
  c->scope[c->scope_count].depth = c->depth;
  c->scope_count++;
  *out = c->inst_count++;
  return GLAY_OK;
}

/* The innermost counter of a name, instantiated with 0 when there is none (4.4.2: counter-increment, counter-set,
   counter() and counters() instantiate one "when not otherwise present"). */
static GLAY_Result existing(GLAY_Counters * c, const char * name, size_t length, size_t * out, GLAY_Error * error) {
  size_t i = innermost(c, name, length);
  if (i != SIZE_MAX) {
    *out = c->scope[i].inst;
    return GLAY_OK;
  }
  return instantiate(c, name, length, false, true, 0, out, error);
}

static GLAY_Result op(GLAY_Counters * c, size_t inst, bool set, int64_t amount, GLAY_Error * error) {
  GROW(c, ops, op_count, op_cap);
  c->ops[c->op_count].inst = inst;
  c->ops[c->op_count].seq = c->seq;
  c->ops[c->op_count].set = set;
  c->ops[c->op_count].amount = amount;
  c->op_count++;
  c->inst[inst].ops++;
  return GLAY_OK;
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

/* Lists 3, 4: instantiate (counter-reset), increment (counter-increment, and a list item's implicit list-item, 4.5),
   set (counter-set), in that order. */
static GLAY_Result apply(GLAY_Counters * c, const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    bool list_item, GLAY_Error * error) {
  const GMARK_CSS_Value * list, * name;
  size_t count, inst;
  bool reversed, has_value, explicit_list_item = false;
  int64_t value;
  GLAY_Result r;
  c->seq++;
  if ((r = items(gmark_css_computed_root(style, props->counter_reset), &list, &count, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = item(&list[i], &name, &reversed, &has_value, &value, error)) != GLAY_OK) {
      return r;
    }
    /* A reversed counter without an integer has no starting value yet; any other defaults to 0. Of several items with
       the same name only the last is honoured (4.1): each replaces the one before, which the element itself created. */
    if ((r = instantiate(c, name->text.data, name->text.length, reversed, has_value || !reversed, value, &inst, error)) !=
        GLAY_OK) {
      return r;
    }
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
    explicit_list_item = explicit_list_item || name_is(name->text.data, name->text.length, "list-item");
    if ((r = existing(c, name->text.data, name->text.length, &inst, error)) != GLAY_OK ||
        (r = op(c, inst, false, has_value ? value : 1, error)) != GLAY_OK) {
      return r;
    }
  }
  if (list_item && !explicit_list_item) {
    /* As if `list-item 1`, or `list-item -1` for a reversed counter, were appended to counter-increment. */
    if ((r = existing(c, "list-item", 9, &inst, error)) != GLAY_OK ||
        (r = op(c, inst, false, c->inst[inst].reversed ? -1 : 1, error)) != GLAY_OK) {
      return r;
    }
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
    if ((r = existing(c, name->text.data, name->text.length, &inst, error)) != GLAY_OK ||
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
  c->depth++;
  return GLAY_OK;
}

void glay__counters_close(GLAY_Counters * c) {
  c->depth--;
  while (c->scope_count && c->scope[c->scope_count - 1].depth > c->depth) {
    c->scope_count--;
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
  c->snap_count++;
  return GLAY_OK;
}

/* The arguments of counter() and counters(), commas dropped: the name, the joining string (counters()), the style. */
static void arguments(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** out, size_t * count, size_t max) {
  for (size_t i = 0; i < v->child_count; i++) {
    const GMARK_CSS_Value * a = &v->children[i];
    if (a->kind == GMARK_CSS_VAL_LIST || a->kind == GMARK_CSS_VAL_BLOCK) {
      arguments(a, out, count, max);
    }
    else if (a->kind != GMARK_CSS_VAL_TOKEN) {
      if (*count < max) {
        out[*count] = a;
      }
      (*count)++;
    }
  }
}

/* Whether a counter style is `decimal`, the one every other style falls back to and the only one built: the predefined
   styles and `@counter-style` rules come from markup (CSS Counter Styles 3), and until it gives them every other style
   is refused by name. A predefined style's name is matched ASCII case-insensitively, and `decimal` cannot be redefined. */
static bool decimal_style(const GMARK_CSS_Value * v) {
  return !v || ((v->kind == GMARK_CSS_VAL_CUSTOM_IDENT || v->kind == GMARK_CSS_VAL_KEYWORD) && text_is(v, "decimal"));
}

#define STYLE_FEATURE "generated content: a counter style other than decimal"

/* counter() or counters(): instantiate the counter if there is none, and read it (Lists 3, 4.6). */
static GLAY_Result counter_function(GLAY_Counters * c, const GLAY_GenContent * g, const GMARK_CSS_Value * v, bool plural,
    GLAY_Error * error) {
  const GMARK_CSS_Value * args[3] = {NULL, NULL, NULL};
  size_t count = 0, inst, first = c->snap_count;
  const GMARK_CSS_Value * name, * sep = NULL, * style;
  GLAY_Result r;
  arguments(v, args, &count, 3);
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
  if (!decimal_style(style)) {
    return g->refuse(g->user, g->node, g->pseudo, STYLE_FEATURE, "3.2", error);
  }
  if (plural) {
    /* Every counter of the name in scope, outermost first. */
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
  c->pieces[c->piece_count].counters = true;
  c->pieces[c->piece_count].text = sep ? sep->text.data : NULL;
  c->pieces[c->piece_count].length = sep ? sep->text.length : 0;
  c->pieces[c->piece_count].snap = first;
  c->pieces[c->piece_count].snaps = c->snap_count - first;
  c->piece_count++;
  return GLAY_OK;
}

/* open-quote, close-quote, no-open-quote and no-close-quote (Generated Content 3, 4.2). */
static GLAY_Result quote(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g, bool open, bool mark,
    GLAY_Error * error) {
  const GMARK_CSS_Value * quotes;
  uint64_t depth;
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
  quotes = gmark_css_computed_root(g->style, props->quotes);
  if (!quotes) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed quotes", "quotes");
  }
  if (glay__is_keyword(quotes, "none")) {
    return GLAY_OK;
  }
  if (glay__is_keyword(quotes, "auto")) {
    /* The content language's quotation marks (Generated Content 3, `quotes: auto`: "appropriate for the content
       language", CLDR's delimiters suggested). No table of them is on hand and the spec gives no fixed fallback, so
       the value waits on that data (design.md §12, quotation marks). */
    return g->refuse(g->user, g->node, g->pseudo, "generated content: quotes: auto", "3.9", error);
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
  if (!decimal_style(type)) {
    return g->refuse(g->user, g->node, g->pseudo, STYLE_FEATURE, "3.2", error);
  }
  /* decimal: the list-item counter, with decimal's prefix (empty) and suffix (". "), CSS Counter Styles 3. A list
     item has incremented its list-item counter, so there is one. */
  if ((r = existing(c, "list-item", 9, &inst, error)) != GLAY_OK || (r = snap(c, inst, error)) != GLAY_OK) {
    return r;
  }
  GROW(c, pieces, piece_count, piece_cap);
  memset(&c->pieces[c->piece_count], 0, sizeof c->pieces[c->piece_count]);
  c->pieces[c->piece_count].counters = true;
  c->pieces[c->piece_count].snap = c->snap_count - 1;
  c->pieces[c->piece_count].snaps = 1;
  c->piece_count++;
  return text_piece(c, ". ", 2, error);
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

GLAY_Result glay__counters_pseudo(GLAY_Counters * c, const GLAY_FlowProps * props, const GLAY_GenContent * g, bool * nonempty,
    GLAY_Error * error) {
  const GMARK_CSS_Value * content = gmark_css_computed_root(g->style, props->content);
  size_t first = c->piece_count;
  GLAY_Result r;
  *nonempty = false;
  if (!content) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed content for a pseudo-element", "content");
  }
  if (g->applies) {
    if ((r = apply(c, props, g->style, g->list_item, error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    c->seq++;
  }
  if (glay__is_keyword(content, "normal")) {
    /* A marker's (Lists 3, 3.2): its image, else its string. */
    const GMARK_CSS_Value * image = gmark_css_computed_root(g->originating, props->list_style_image);
    if (!image) {
      return fail(error, GLAY_ERR_INTERNAL, "markup has no computed list-style-image", "list-style-image");
    }
    if (!glay__is_keyword(image, "none")) {
      /* An image, which is replaced content. Refused, the property reads as its initial value, none. */
      if ((r = g->refuse(g->user, g->node, g->pseudo, "list-style-image: an image", "3.4", error)) != GLAY_OK) {
        return r;
      }
    }
    if ((r = marker_string(c, props, g, error)) != GLAY_OK) {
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
      r = GLAY_OK;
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
          /* Generated Content 3, 3: the element's contents, unless an earlier user took them. The element is always
             that user: its own content computes to `contents` (normal), behaves as normal (none), or has no effect (a
             content list); and one replaced by an image has no ::before or ::after. So here it is nothing. (The
             section's example, which moves an element's contents into its ::after when the element's content is none,
             contradicts the definition of none; the definition is followed.) */
        }
        else if (text_is(v, "disc") || text_is(v, "circle") || text_is(v, "square") || text_is(v, "disclosure-open") ||
                 text_is(v, "disclosure-closed")) {
          /* A <symbolic-glyph>: a predefined symbolic counter style's symbol. */
          r = g->refuse(g->user, g->node, g->pseudo, STYLE_FEATURE, "3.2", error);
        }
        else {
          return fail(error, GLAY_ERR_INTERNAL, "markup gave a content keyword layout does not know", "content");
        }
      }
      else if (v->kind == GMARK_CSS_VAL_FUNCTION) {
        switch (glay__content_function(v)) {
        case GLAY_CONTENT_FN_COUNTER:
          r = counter_function(c, g, v, false, error);
          break;
        case GLAY_CONTENT_FN_COUNTERS:
          r = counter_function(c, g, v, true, error);
          break;
        case GLAY_CONTENT_FN_TARGET:
          /* A link target's counter or text: a forward reference, and most often to the page counter, so with
             pagination. */
          r = g->refuse(g->user, g->node, g->pseudo, "generated content: cross-references", "7", error);
          break;
        case GLAY_CONTENT_FN_NAMED_STRING:
          /* string() reads a named string as of a page (string-set), content() is string-set's own: pagination's. */
          r = g->refuse(g->user, g->node, g->pseudo, "generated content: named strings", "7", error);
          break;
        case GLAY_CONTENT_FN_LEADER:
          /* A leader fills the rest of its line with copies of its string, aligned across lines (Generated Content
             3, leaders): layout-inline has no span that fills the space left on a line (design.md §12, leaders). */
          r = g->refuse(g->user, g->node, g->pseudo, "generated content: leader()", "1b", error);
          break;
        case GLAY_CONTENT_FN_IMAGE:
          r = g->refuse(g->user, g->node, g->pseudo, "generated content: an image", "3.4", error);
          break;
        default:
          return fail(error, GLAY_ERR_INTERNAL, "markup gave a content function layout does not know", "content");
        }
      }
      else if (v->kind == GMARK_CSS_VAL_URL) {
        r = g->refuse(g->user, g->node, g->pseudo, "generated content: an image", "3.4", error);
      }
      else {
        return fail(error, GLAY_ERR_INTERNAL, "markup gave a content item of a kind that is not one", "content");
      }
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  for (size_t i = first; i < c->piece_count && !*nonempty; i++) {
    /* A counter's representation in decimal is never empty. */
    *nonempty = c->pieces[i].counters || c->pieces[i].length > 0;
  }
  if (!g->box) {
    c->piece_count = first; /* its snapshots stay; nothing reads them */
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

static GLAY_Result append_text(const GLAY_Allocator * a, char ** buf, size_t * length, size_t * cap, const char * s, size_t n,
    GLAY_Error * error) {
  if (n > SIZE_MAX - *length - 1) {
    return fail(error, GLAY_ERR_OOM, "Generated text too long to hold", NULL);
  }
  if (*length + n + 1 > *cap) {
    void * g = grow(a, *buf, cap, *length + n + 1, 1);
    if (!g) {
      return fail(error, GLAY_ERR_OOM, "Out of memory writing generated text", NULL);
    }
    *buf = (char *)g;
  }
  if (n) {
    memcpy(*buf + *length, s, n);
  }
  *length += n;
  return GLAY_OK;
}

/* decimal (CSS Counter Styles 3): the digits, after `-` (its negative sign) when below zero. */
static size_t decimal(int64_t v, char * out) {
  char digits[24];
  size_t n = 0, len = 0;
  uint64_t m = v < 0 ? (uint64_t)(-(v + 1)) + 1u : (uint64_t)v;
  do {
    digits[n++] = (char)('0' + (int)(m % 10u));
    m /= 10u;
  } while (m);
  if (v < 0) {
    out[len++] = '-';
  }
  while (n) {
    out[len++] = digits[--n];
  }
  return len;
}

GLAY_Result glay__counters_finish(GLAY_Counters * c, GLAY_Error * error) {
  const GLAY_Allocator * a = c->a;
  size_t * offset = NULL, * order = NULL, * fill = NULL;
  int64_t * values = NULL;
  char * buf = NULL;
  size_t buf_length = 0, buf_cap = 0;
  GLAY_Result r = GLAY_OK;
  if (c->target_count == 0) {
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
    int64_t v = in->has_initial ? in->initial : computed_initial(c, &order[offset[i]], in->ops);
    int64_t * out = &values[offset[i] + i];
    out[0] = v;
    for (size_t k = 0; k < in->ops; k++) {
      const Op * o = &c->ops[order[offset[i] + k]];
      v = o->set ? clamp32(o->amount) : clamp32(v + o->amount);
      out[k + 1] = v;
    }
  }
  for (size_t t = 0; t < c->target_count && r == GLAY_OK; t++) {
    const Target * tg = &c->targets[t];
    buf_length = 0;
    for (size_t p = tg->piece; p < tg->piece + tg->pieces && r == GLAY_OK; p++) {
      const Piece * pc = &c->pieces[p];
      if (!pc->counters) {
        r = append_text(a, &buf, &buf_length, &buf_cap, pc->text, pc->length, error);
        continue;
      }
      for (size_t s = 0; s < pc->snaps && r == GLAY_OK; s++) {
        const Snap * sn = &c->snaps[pc->snap + s];
        char digits[24];
        size_t n = decimal(values[offset[sn->inst] + sn->inst + sn->k], digits);
        if (s) {
          r = append_text(a, &buf, &buf_length, &buf_cap, pc->text, pc->length, error);
        }
        if (r == GLAY_OK) {
          r = append_text(a, &buf, &buf_length, &buf_cap, digits, n, error);
        }
      }
    }
    if (r == GLAY_OK) {
      r = glay__box_set_text(tg->box, buf ? buf : "", buf_length, error);
    }
  }
out:
  a->free_fn(a->ctx, offset);
  a->free_fn(a->ctx, fill);
  a->free_fn(a->ctx, order);
  a->free_fn(a->ctx, values);
  a->free_fn(a->ctx, buf);
  return r;
}
