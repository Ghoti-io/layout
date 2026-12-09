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
 * Ruby's structure (design.md §12, "Ruby"): CSS Ruby 1's anonymous box fixup (2.2) and annotation pairing (2.3), done
 * over the box tree as if the anonymous boxes were there (2.2: "The UA is not required to create any of these
 * anonymous boxes ... as long as pairing and layout behaves as if they existed"). Box generation makes every ruby box
 * an inline box; the plan here says which boxes are the bases and which the annotations, and box generation's check and
 * the inline layout read the same plan.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/box.h>

#include "../core/box_internal.h"
#include "inline_internal.h"

#include <stdint.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
  return result;
}

GLAY_RubyRole glay__ruby_role(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  /* Only an inline box is a ruby box: a text run and a forced break are not, and a replaced element whose display is a
     ruby one "is handled as having a used value of 'inline'" (CSS Display 3, 2.4), an atomic inline like any other. */
  if (!box || glay_box_mode(box) != &env->inline_mode) {
    return GLAY_RUBY_NONE;
  }
  return glay__ruby_role_of(env->flow, (const GMARK_CSS_Computed_Style *)glay_box_style(box));
}

bool glay__ruby_principal(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Mode * m = box ? glay_box_mode(box) : NULL;
  /* A text run and an anonymous box share their parent's style, and are no box of its own. */
  if (!m || glay_box_anonymous(box) || (m != &env->inline_mode && m->step != glay__block_step)) {
    return false;
  }
  return glay__ruby_role_of(env->flow, (const GMARK_CSS_Computed_Style *)glay_box_style(box)) == GLAY_RUBY_PRINCIPAL;
}

static bool internal(GLAY_RubyRole role) {
  return role == GLAY_RUBY_BASE || role == GLAY_RUBY_TEXT || role == GLAY_RUBY_BASE_CONTAINER || role == GLAY_RUBY_TEXT_CONTAINER;
}

/* White space (CSS Text 3, 4.1: spaces, tabs and segment breaks; a carriage return is a segment break's part). */
static bool white(const char * t, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (t[i] != ' ' && t[i] != '\t' && t[i] != '\n' && t[i] != '\r') {
      return false;
    }
  }
  return true;
}

/* A text run's box of white space alone (or of nothing). */
static bool white_box(const GLAY_InlineEnv * env, const GLAY_Box * k) {
  size_t n = 0;
  const char * t;
  if (!glay__inline_text(env, k)) {
    return false;
  }
  t = glay_box_text(k, &n);
  return !t || white(t, n);
}

bool glay__ruby_run_start(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * p = glay_box_parent(box);
  bool in_run = false; /* the siblings before `box` end in an internal ruby box, and white space after it */
  if (!internal(glay__ruby_role(env, box)) || !p || glay__ruby_role(env, p) != GLAY_RUBY_NONE || glay__ruby_principal(env, p)) {
    return false; /* properly parented, or in a principal box's ruby container */
  }
  for (const GLAY_Box * k = glay_box_first_child(p); k && k != box; k = glay_box_next_sibling(k)) {
    if (internal(glay__ruby_role(env, k))) {
      in_run = true;
    }
    else if (!white_box(env, k)) {
      in_run = false;
    }
  }
  return !in_run;
}

/* ---- the fixup ---- */

/* One child of a ruby box after 2.2 steps 2 and 3: an internal ruby box, or a run of text and inline-level boxes (an
   anonymous base or annotation, or intra-ruby white space when it is white space alone). */
typedef enum ItemKind { IT_CONTENT = 0, IT_SPACE, IT_BASE, IT_TEXT, IT_BC, IT_TC } ItemKind;

typedef struct Item {
  ItemKind kind;
  const GLAY_Box * first, * last;
  bool gone;  /* removed (2.2 steps 4 and 5) */
  bool segment; /* white space kept as inter-segment white space (2.2 step 5) */
  bool between; /* white space kept as inter-annotation white space (2.2 step 6) */
} Item;

typedef struct Items {
  Item * v;
  size_t n, cap;
} Items;

typedef struct Fix {
  const GLAY_InlineEnv * env;
  GLAY_RubyPlan * plan;
  GLAY_Error * error;
} Fix;

static void refuse(GLAY_RubyPlan * plan, const GLAY_Box * at, const char * feature, const char * step) {
  if (!plan->feature) {
    plan->feature = feature;
    plan->step = step;
    plan->at = at;
  }
}

static GLAY_Result push(Fix * f, Items * it, Item item) {
  if (it->n == it->cap) {
    size_t cap = it->cap ? it->cap * 2 : 8;
    Item * grown;
    if (cap > SIZE_MAX / sizeof *grown) {
      return fail(f->error, GLAY_ERR_OOM, "A ruby is too large to hold", NULL);
    }
    grown = (Item *)f->env->a->realloc_fn(f->env->a->ctx, it->v, cap * sizeof *grown);
    if (!grown) {
      return fail(f->error, GLAY_ERR_OOM, "Out of memory pairing a ruby", NULL);
    }
    it->v = grown;
    it->cap = cap;
  }
  it->v[it->n++] = item;
  return GLAY_OK;
}

static void items_free(Fix * f, Items * it) {
  f->env->a->free_fn(f->env->a->ctx, it->v);
  it->v = NULL;
  it->n = it->cap = 0;
}

/* The children `first` to `last` (to the end when `last` is NULL) as items (2.2 steps 2 and 3). */
static GLAY_Result items_of(Fix * f, const GLAY_Box * first, const GLAY_Box * last, Items * out) {
  const GLAY_InlineEnv * env = f->env;
  GLAY_Result r;
  for (const GLAY_Box * k = first; k; k = k == last ? NULL : glay_box_next_sibling(k)) {
    GLAY_RubyRole role = glay__ruby_role(env, k);
    if (internal(role)) {
      Item item;
      memset(&item, 0, sizeof item);
      item.kind = role == GLAY_RUBY_BASE ? IT_BASE : role == GLAY_RUBY_TEXT ? IT_TEXT : role == GLAY_RUBY_BASE_CONTAINER ? IT_BC : IT_TC;
      item.first = item.last = k;
      if ((r = push(f, out, item)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (out->n && (out->v[out->n - 1].kind == IT_CONTENT || out->v[out->n - 1].kind == IT_SPACE)) {
      Item * prev = &out->v[out->n - 1];
      prev->last = k;
      if (!white_box(env, k)) {
        prev->kind = IT_CONTENT;
      }
      continue;
    }
    {
      Item item;
      memset(&item, 0, sizeof item);
      item.kind = white_box(env, k) ? IT_SPACE : IT_CONTENT;
      item.first = item.last = k;
      if ((r = push(f, out, item)) != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

/* What an item counts as beside white space (2.2 steps 5 and 6): in a ruby container or base container, content is an
   anonymous base; in an annotation container, an anonymous annotation. */
static ItemKind as_seen(const Item * it, bool in_tc) {
  if (it->kind == IT_CONTENT) {
    return in_tc ? IT_TEXT : IT_BASE;
  }
  return it->kind;
}

static const Item * live(const Items * it, size_t i, int step) {
  for (size_t j = i; step < 0 ? j-- > 0 : ++j < it->n;) {
    if (!it->v[j].gone) {
      return &it->v[j];
    }
  }
  return NULL;
}

/* 2.2 steps 4 to 6 on the children of one ruby box, `in_tc` for an annotation container's. */
static void space_fix(Items * it, bool in_tc) {
  size_t live_count = 0;
  for (size_t i = 0; i < it->n; i++) {
    live_count += !it->v[i].gone;
  }
  /* Step 4: leading and trailing intra-ruby white space, unless it is the sole child. */
  if (live_count > 1) {
    if (it->v[0].kind == IT_SPACE) {
      it->v[0].gone = true;
    }
    if (it->v[it->n - 1].kind == IT_SPACE) {
      it->v[it->n - 1].gone = true;
    }
  }
  /* Step 5: inter-level white space, before an annotation container, or before an annotation not after one. */
  for (size_t i = 0; i < it->n; i++) {
    Item * s = &it->v[i];
    const Item * prev, * next;
    if (s->kind != IT_SPACE || s->gone) {
      continue;
    }
    prev = live(it, i, -1);
    next = live(it, i, 1);
    if (next && (next->kind == IT_TC || (as_seen(next, in_tc) == IT_TEXT && !(prev && as_seen(prev, in_tc) == IT_TEXT)))) {
      s->gone = true;
    }
  }
  /* Step 6: what is left between two bases is inter-base white space, between two annotations inter-annotation white
     space, and between segments inter-segment white space. */
  for (size_t i = 0; i < it->n; i++) {
    Item * s = &it->v[i];
    const Item * prev, * next;
    ItemKind pk, nk;
    if (s->kind != IT_SPACE || s->gone) {
      continue;
    }
    prev = live(it, i, -1);
    next = live(it, i, 1);
    if (!prev || !next) {
      continue; /* the sole child: base-level white space of a ruby that has nothing else */
    }
    pk = as_seen(prev, in_tc);
    nk = as_seen(next, in_tc);
    if (pk == IT_TEXT && nk == IT_TEXT) {
      s->between = true;
    }
    else if ((pk == IT_TEXT || pk == IT_TC) && (nk == IT_BASE || nk == IT_BC)) {
      s->segment = true;
    }
    else if ((pk == IT_BASE || pk == IT_BC) && nk == IT_BC) {
      s->segment = true;
    }
    else if (pk == IT_BC && (nk == IT_BASE || nk == IT_BC)) {
      s->segment = true;
    }
  }
}

/* What a base's or anonymous base's content holds that layout does not lay out as ruby: a ruby box at any depth (nested
   ruby, which layout-inline's annotations on one paragraph cannot express: their ranges are disjoint or the same), and a
   forced line break. A ::first-letter is an inline box in it like any other. */
static void base_content(Fix * f, const GLAY_Box * first, const GLAY_Box * last) {
  const GLAY_InlineEnv * env = f->env;
  for (const GLAY_Box * top = first; top; top = top == last ? NULL : glay_box_next_sibling(top)) {
    const GLAY_Box * k = top;
    while (k) {
      if (glay__ruby_role(env, k) != GLAY_RUBY_NONE) {
        refuse(f->plan, k, "ruby inside a ruby base (layout-inline's annotations on one paragraph cover ranges that are disjoint or "
               "the same)", "1b");
      }
      else if (glay__inline_break(env, k)) {
        /* CSS Ruby 1, "Breaking Within Bases": "Line-breaking within a ruby base is only allowed if the 'white-space'
           property of the ruby base and all its parallel annotations allow it, and there exists a soft wrap
           opportunity within ... the content of each base/annotation box"; it does not say what a forced break is
           where that does not hold. layout-inline breaks the ruby there, but splits its annotations' text by code point
           count rather than at a soft wrap opportunity, and leaves each fragment of the ruby as wide as its bases, so a
           wider part of an annotation overhangs the line's start. */
        refuse(f->plan, k, "a forced line break in a ruby base (layout-inline splits its annotations' text by code point "
               "count rather than at a soft wrap opportunity, and does not widen a fragment of the ruby to its part of an "
               "annotation)", "1b");
      }
      if (glay_box_mode(k) == &env->inline_mode && glay_box_first_child(k)) {
        k = glay_box_first_child(k);
        continue;
      }
      while (k && k != top && !glay_box_next_sibling(k)) {
        k = glay_box_parent(k);
      }
      k = !k || k == top ? NULL : glay_box_next_sibling(k);
    }
  }
}

/* An annotation's content: text runs, forced line breaks and nested ruby alone (layout-inline's annotation is text in
   one style, with no boxes; a nested ruby's bases are that text, its annotations the annotation's children, which the
   inline layout plans and checks: glay__ruby_nested()). */
static void annotation_content(Fix * f, const GLAY_Box * first, const GLAY_Box * last) {
  const GLAY_InlineEnv * env = f->env;
  for (const GLAY_Box * k = first; k; k = k == last ? NULL : glay_box_next_sibling(k)) {
    if (glay__inline_text(env, k) || glay__ruby_role(env, k) != GLAY_RUBY_NONE) {
      continue;
    }
    if (glay__inline_break(env, k)) {
      continue; /* converted as a collapsible segment break (inline.c, ruby_space()) */
    }
    else {
      refuse(f->plan, k, "an inline box or atomic inline in a ruby annotation (layout-inline's annotation text has no boxes)",
          "1b");
    }
  }
}

static GLAY_Result add_base(Fix * f, GLAY_RubyBase base) {
  GLAY_RubyPlan * p = f->plan;
  if (p->base_count == p->base_cap) {
    size_t cap = p->base_cap ? p->base_cap * 2 : 8;
    GLAY_RubyBase * grown;
    if (cap > SIZE_MAX / sizeof *grown) {
      return fail(f->error, GLAY_ERR_OOM, "A ruby is too large to hold", NULL);
    }
    grown = (GLAY_RubyBase *)f->env->a->realloc_fn(f->env->a->ctx, p->bases, cap * sizeof *grown);
    if (!grown) {
      return fail(f->error, GLAY_ERR_OOM, "Out of memory pairing a ruby", NULL);
    }
    p->bases = grown;
    p->base_cap = cap;
  }
  p->bases[p->base_count++] = base;
  return GLAY_OK;
}

static GLAY_Result add_annotation(Fix * f, GLAY_RubyAnnotation a) {
  GLAY_RubyPlan * p = f->plan;
  if (p->annotation_count == p->annotation_cap) {
    size_t cap = p->annotation_cap ? p->annotation_cap * 2 : 8;
    GLAY_RubyAnnotation * grown;
    if (cap > SIZE_MAX / sizeof *grown) {
      return fail(f->error, GLAY_ERR_OOM, "A ruby is too large to hold", NULL);
    }
    grown = (GLAY_RubyAnnotation *)f->env->a->realloc_fn(f->env->a->ctx, p->annotations, cap * sizeof *grown);
    if (!grown) {
      return fail(f->error, GLAY_ERR_OOM, "Out of memory pairing a ruby", NULL);
    }
    p->annotations = grown;
    p->annotation_cap = cap;
  }
  p->annotations[p->annotation_count++] = a;
  return GLAY_OK;
}

/* `base` put at index `at` of the plan's bases, those from there on moved up one. */
static GLAY_Result insert_base(Fix * f, size_t at, GLAY_RubyBase base) {
  GLAY_RubyPlan * p = f->plan;
  GLAY_Result r = add_base(f, base);
  if (r != GLAY_OK) {
    return r;
  }
  memmove(&p->bases[at + 1], &p->bases[at], (p->base_count - 1 - at) * sizeof *p->bases);
  p->bases[at] = base;
  return GLAY_OK;
}

/* One annotation level of a segment: an annotation container's children (`box` its box), or the run of annotations an
   anonymous one wraps (`box` NULL, items[from, to)). */
typedef struct Level {
  const GLAY_Box * box;
  size_t from, to;
} Level;

/* A segment (2.3.1): its base container's items (an anonymous one's: items[from, to) of the ruby's; an element's: `bc`)
   and its levels, as many as it has (`levels` grows, and is kept from one segment to the next: segment_open()). */
typedef struct Segment {
  const GLAY_Box * bc;
  size_t from, to;
  Level * levels;
  size_t level_count, level_cap;
} Segment;

/* `sg` emptied for a new segment, its levels' room kept. */
static void segment_open(Segment * sg) {
  Level * levels = sg->levels;
  size_t cap = sg->level_cap;
  memset(sg, 0, sizeof *sg);
  sg->levels = levels;
  sg->level_cap = cap;
}

/* Room in `sg` for one more level. */
static GLAY_Result level_room(Fix * f, Segment * sg) {
  const GLAY_Allocator * a = f->env->a;
  size_t cap;
  Level * grown;
  if (sg->level_count < sg->level_cap) {
    return GLAY_OK;
  }
  cap = sg->level_cap ? sg->level_cap * 2 : 4;
  if (cap > SIZE_MAX / sizeof *grown || !(grown = (Level *)a->realloc_fn(a->ctx, sg->levels, cap * sizeof *grown))) {
    return fail(f->error, GLAY_ERR_OOM, "Out of memory holding a ruby's annotation levels", NULL);
  }
  sg->levels = grown;
  sg->level_cap = cap;
  return GLAY_OK;
}

/* The bases of a base container, added to the plan (inter-base white space among them): `items` are its children, the
   base container `bc` (NULL for an anonymous one). Their indices go from *first; `*real` counts the bases that are not
   white space, and `real_at` (when given, as long as the items) records the plan index of each. */
static GLAY_Result bases_of(Fix * f, const Items * items, size_t from, size_t to, const GLAY_Box * bc, size_t * real,
    size_t * real_at) {
  GLAY_Result r;
  *real = 0;
  for (size_t i = from; i < to; i++) {
    const Item * it = &items->v[i];
    GLAY_RubyBase base;
    if (it->gone) {
      continue;
    }
    memset(&base, 0, sizeof base);
    base.container = bc;
    base.first = it->first;
    base.last = it->last;
    switch (as_seen(it, false)) {
    case IT_BASE:
      base.kind = it->kind == IT_BASE ? GLAY_RUBY_BASE_BOX : GLAY_RUBY_BASE_ANON;
      if (it->kind == IT_BASE) {
        base_content(f, glay_box_first_child(it->first), NULL);
      }
      else {
        base_content(f, it->first, it->last);
      }
      if (real_at) {
        real_at[*real] = f->plan->base_count;
      }
      ++*real;
      break;
    case IT_SPACE:
      base.kind = GLAY_RUBY_BASE_SPACE;
      break;
    default:
      refuse(f->plan, it->first, "ruby inside a ruby base container (layout-inline's annotations on one paragraph cover ranges that "
             "are disjoint or the same)", "1b");
      continue;
    }
    if ((r = add_base(f, base)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* A level's annotations as items (an annotation container's children, fixed up; an anonymous one's, as they are). */
static GLAY_Result level_items(Fix * f, const Items * ruby_items, const Level * lv, Items * out) {
  GLAY_Result r;
  if (!lv->box) {
    for (size_t i = lv->from; i < lv->to; i++) {
      if (!ruby_items->v[i].gone && (r = push(f, out, ruby_items->v[i])) != GLAY_OK) {
        return r;
      }
    }
    return GLAY_OK;
  }
  if ((r = items_of(f, glay_box_first_child(lv->box), NULL, out)) != GLAY_OK) {
    return r;
  }
  /* 2.2 step 2: a ruby base, base container or annotation container in an annotation container is improperly
     contained, and with the ones beside it (and the white space between) is wrapped in an anonymous ruby container,
     which step 3 then wraps, with the inline content beside it, in an anonymous annotation: content here (its nested
     ruby glay__ruby_nested() finds). */
  {
    size_t o = 0;
    for (size_t i = 0; i < out->n; i++) {
      Item it = out->v[i];
      bool content = it.kind == IT_CONTENT || it.kind == IT_SPACE;
      if (it.kind == IT_BASE || it.kind == IT_BC || it.kind == IT_TC) {
        it.kind = IT_CONTENT;
        content = true;
      }
      if (content && o && (out->v[o - 1].kind == IT_CONTENT || out->v[o - 1].kind == IT_SPACE) &&
          (it.kind == IT_CONTENT || out->v[o - 1].kind == IT_CONTENT)) {
        out->v[o - 1].last = it.last;
        out->v[o - 1].kind = IT_CONTENT;
        continue;
      }
      out->v[o++] = it;
    }
    out->n = o;
  }
  space_fix(out, true);
  return GLAY_OK;
}

/* Whether a level's items hold an annotation. */
static bool level_holds_text(const Items * it) {
  for (size_t i = 0; i < it->n; i++) {
    if (!it->v[i].gone && as_seen(&it->v[i], true) == IT_TEXT) {
      return true;
    }
  }
  return false;
}

/* One segment's bases and annotations, paired (2.3.2), added to the plan. */
static GLAY_Result segment_pair(Fix * f, const Items * items, const Segment * sg) {
  GLAY_RubyPlan * p = f->plan;
  size_t seg = p->segment_count++;
  size_t start = p->base_count, real = 0, need = 0, spanning = 0, per_base = 0;
  size_t * real_at = NULL, * gap = NULL;
  Items * lv_items = NULL;
  bool * spans = NULL;
  Items bc_items;
  GLAY_Result r = GLAY_OK;
  memset(&bc_items, 0, sizeof bc_items);
  if (sg->level_count) {
    const GLAY_Allocator * a = f->env->a;
    lv_items = (Items *)a->calloc_fn(a->ctx, sg->level_count, sizeof *lv_items);
    spans = (bool *)a->calloc_fn(a->ctx, sg->level_count, sizeof *spans);
    if (!lv_items || !spans) {
      r = fail(f->error, GLAY_ERR_OOM, "Out of memory pairing a ruby's annotation levels", NULL);
      goto done;
    }
  }
  if (sg->bc) {
    if ((r = items_of(f, glay_box_first_child(sg->bc), NULL, &bc_items)) != GLAY_OK) {
      goto done;
    }
    space_fix(&bc_items, false);
  }
  /* The levels' annotations, and how many bases they need. */
  for (size_t l = 0; l < sg->level_count; l++) {
    size_t count = 0;
    bool anon_only;
    if ((r = level_items(f, items, &sg->levels[l], &lv_items[l])) != GLAY_OK) {
      goto done;
    }
    for (size_t i = 0; i < lv_items[l].n; i++) {
      const Item * it = &lv_items[l].v[i];
      if (it->gone) {
        continue;
      }
      if (as_seen(it, true) != IT_TEXT) {
        continue; /* white space: a level holds annotations and white space alone (level_items()) */
      }
      count++;
    }
    /* 2.3.2: a container of one anonymous annotation spans its segment's bases; and one with no in-flow content "is
       sized and positioned as if it contained a single empty ruby annotation" (3.1.2), an anonymous one, which spans
       them too (segment_pair()'s pairing gives it). */
    anon_only = (count == 1 || count == 0) && sg->levels[l].box;
    for (size_t i = 0; anon_only && i < lv_items[l].n; i++) {
      if (!lv_items[l].v[i].gone && lv_items[l].v[i].kind == IT_TEXT) {
        anon_only = false;
      }
    }
    spans[l] = anon_only;
    if (anon_only) {
      spanning++;
    }
    else {
      per_base += count > 0;
      need = count > need ? count : need;
    }
  }
  /* The base container's bases. */
  {
    size_t slots = (sg->bc ? bc_items.n : sg->to - sg->from) + need + 1;
    if (slots > SIZE_MAX / sizeof *real_at ||
        !(real_at = (size_t *)f->env->a->calloc_fn(f->env->a->ctx, slots, sizeof *real_at))) {
      r = fail(f->error, GLAY_ERR_OOM, "Out of memory pairing a ruby", NULL);
      goto done;
    }
  }
  if (sg->bc) {
    r = bases_of(f, &bc_items, 0, bc_items.n, sg->bc, &real, real_at);
  }
  else {
    r = bases_of(f, items, sg->from, sg->to, NULL, &real, real_at);
  }
  if (r != GLAY_OK) {
    goto done;
  }
  /* 2.3.2: annotations past the bases pair with anonymous empty bases at the end of the base container; a base container
     with no base is as if it held one empty base (CSS Ruby 1, 3.1.2), which a spanning annotation spans. */
  while (real < need || (real == 0 && spanning)) {
    GLAY_RubyBase empty;
    memset(&empty, 0, sizeof empty);
    empty.kind = GLAY_RUBY_BASE_EMPTY;
    empty.container = sg->bc;
    real_at[real++] = p->base_count;
    if ((r = add_base(f, empty)) != GLAY_OK) {
      goto done;
    }
  }
  /* 2.3.2: "Intra-level white space does not participate in standard annotation pairing. However, if the
     immediately-adjacent ruby bases or ruby annotations are paired with two ruby bases or annotations that surround
     corresponding intra-level white space in another level, then the so-corresponding intra-level white space boxes are
     also paired ... with two ruby bases or annotations with no intervening intra-level white space, then the
     intra-level white space box pairs with an anonymous empty intra-level white space box assumed to exist between
     them": the inter-annotation white space after a level's annotation c pairs with the inter-base white space between
     the bases annotations c and c + 1 pair with, or with an anonymous empty base put between them (`gap[c]`). */
  if (sg->level_count) {
    bool * need = NULL;
    if (!(gap = (size_t *)f->env->a->calloc_fn(f->env->a->ctx, real + 1, sizeof *gap)) ||
        !(need = (bool *)f->env->a->calloc_fn(f->env->a->ctx, real + 1, sizeof *need))) {
      f->env->a->free_fn(f->env->a->ctx, need);
      r = fail(f->error, GLAY_ERR_OOM, "Out of memory pairing a ruby's white space", NULL);
      goto done;
    }
    for (size_t l = 0; l < sg->level_count; l++) {
      size_t c = 0;
      for (size_t i = 0; !spans[l] && i < lv_items[l].n; i++) {
        const Item * it = &lv_items[l].v[i];
        if (it->gone) {
          continue;
        }
        if (as_seen(it, true) == IT_TEXT) {
          c++;
        }
        else if (it->kind == IT_SPACE && it->between && c > 0 && c < real) {
          need[c] = true;
        }
      }
    }
    for (size_t c = 1; c < real && r == GLAY_OK; c++) {
      size_t lo = real_at[c - 1], hi = real_at[c];
      if (!need[c]) {
        continue;
      }
      for (size_t k = lo + 1; k < hi && !gap[c]; k++) {
        if (p->bases[k].kind == GLAY_RUBY_BASE_SPACE) {
          gap[c] = k;
        }
      }
      if (!gap[c]) {
        GLAY_RubyBase empty;
        memset(&empty, 0, sizeof empty);
        empty.kind = GLAY_RUBY_BASE_EMPTY;
        empty.container = sg->bc;
        if ((r = insert_base(f, lo + 1, empty)) == GLAY_OK) {
          gap[c] = lo + 1;
          for (size_t d = c; d < real; d++) {
            real_at[d]++;
          }
        }
      }
    }
    f->env->a->free_fn(f->env->a->ctx, need);
    if (r != GLAY_OK) {
      goto done;
    }
  }
  if (spanning && per_base && real > 1) {
    refuse(p, sg->levels[0].box ? sg->levels[0].box : p->bases[start].first,
        "a spanning ruby annotation over bases that another level annotates one by one (layout-inline's annotations on one "
        "paragraph cover ranges that are disjoint or the same)",
        "1b");
  }
  /* Pairing, level by level. */
  for (size_t l = 0; l < sg->level_count; l++) {
    size_t j = 0;
    if (spans[l] && !level_holds_text(&lv_items[l])) {
      /* An empty annotation container's one empty annotation (3.1.2), over its segment's bases. */
      GLAY_RubyAnnotation a;
      memset(&a, 0, sizeof a);
      a.container = sg->levels[l].box;
      a.empty = true;
      a.segment = seg;
      a.level = l;
      a.base_first = start;
      a.base_last = p->base_count - 1;
      if ((r = add_annotation(f, a)) != GLAY_OK) {
        goto done;
      }
      continue;
    }
    for (size_t i = 0; i < lv_items[l].n; i++) {
      const Item * it = &lv_items[l].v[i];
      GLAY_RubyAnnotation a;
      if (!it->gone && it->kind == IT_SPACE && it->between && gap && j < real && gap[j]) {
        /* Inter-annotation white space, in the column of the white space between the bases (above). */
        memset(&a, 0, sizeof a);
        a.first = it->first;
        a.last = it->last;
        a.container = sg->levels[l].box;
        a.white_space = true;
        a.segment = seg;
        a.level = l;
        a.base_first = a.base_last = gap[j];
        if ((r = add_annotation(f, a)) != GLAY_OK) {
          goto done;
        }
        continue;
      }
      if (it->gone || as_seen(it, true) != IT_TEXT) {
        continue;
      }
      memset(&a, 0, sizeof a);
      a.box = it->kind == IT_TEXT ? it->first : NULL;
      a.first = a.box ? glay_box_first_child(a.box) : it->first;
      a.last = a.box ? NULL : it->last;
      a.container = sg->levels[l].box;
      a.segment = seg;
      a.level = l;
      if (spans[l]) {
        a.base_first = start;
        a.base_last = p->base_count - 1;
      }
      else {
        if (j >= real) {
          r = fail(f->error, GLAY_ERR_INTERNAL, "A ruby annotation was paired past its segment's last base", NULL);
          goto done;
        }
        a.base_first = a.base_last = real_at[j++];
      }
      if (a.box) {
        annotation_content(f, glay_box_first_child(a.box), NULL);
      }
      else {
        annotation_content(f, a.first, a.last);
      }
      if ((r = add_annotation(f, a)) != GLAY_OK) {
        goto done;
      }
    }
  }
done:
  for (size_t l = 0; lv_items && l < sg->level_count; l++) {
    items_free(f, &lv_items[l]);
  }
  f->env->a->free_fn(f->env->a->ctx, lv_items);
  f->env->a->free_fn(f->env->a->ctx, spans);
  items_free(f, &bc_items);
  f->env->a->free_fn(f->env->a->ctx, real_at);
  f->env->a->free_fn(f->env->a->ctx, gap);
  return r;
}

/* The segments of a ruby container's (fixed up) children, each paired (2.3.1). */
static GLAY_Result segments_of(Fix * f, const Items * items) {
  Segment sg;
  bool open = false; /* sg holds a segment */
  ItemKind prev = IT_CONTENT; /* the kind of the last item that is not gone */
  GLAY_Result r = GLAY_OK;
  memset(&sg, 0, sizeof sg);
  for (size_t i = 0; i <= items->n; i++) {
    const Item * it = i < items->n ? &items->v[i] : NULL;
    ItemKind k;
    if (it && it->gone) {
      continue;
    }
    k = it ? as_seen(it, false) : IT_CONTENT;
    if (it && it->between && open && sg.level_count && !sg.levels[sg.level_count - 1].box) {
      /* Inter-annotation white space in the run of annotations an anonymous container wraps: part of its level. */
      sg.levels[sg.level_count - 1].to = i + 1;
      continue;
    }
    if (it && (k == IT_TEXT || k == IT_TC)) {
      ItemKind was = prev;
      prev = k;
      /* A level: an annotation container, or the run of annotations an anonymous one wraps (2.2 step 7). */
      if (!open) {
        segment_open(&sg); /* 2.3.1: a segment whose first is an annotation container has an empty base container */
        sg.from = sg.to = i;
        open = true;
      }
      if (k == IT_TEXT && was == IT_TEXT && sg.level_count && !sg.levels[sg.level_count - 1].box) {
        sg.levels[sg.level_count - 1].to = i + 1;
        continue;
      }
      if ((r = level_room(f, &sg)) != GLAY_OK) {
        break;
      }
      sg.levels[sg.level_count].box = k == IT_TC ? it->first : NULL;
      sg.levels[sg.level_count].from = i;
      sg.levels[sg.level_count].to = i + 1;
      sg.level_count++;
      continue;
    }
    /* Base level: it continues the open segment's anonymous base container when that has no level yet and this is a
       base or inter-base white space; anything else closes it. */
    if (it && open && !sg.level_count && !sg.bc && (k == IT_BASE || (k == IT_SPACE && !it->segment))) {
      sg.to = i + 1;
      prev = k;
      continue;
    }
    if (open) {
      if ((r = segment_pair(f, items, &sg)) != GLAY_OK) {
        break;
      }
      open = false;
    }
    if (!it) {
      break;
    }
    prev = k;
    if (k == IT_SPACE) {
      /* Inter-segment white space, a segment of its own (2.3.1), or a ruby's sole child; base-level text. */
      GLAY_RubyBase space;
      memset(&space, 0, sizeof space);
      space.kind = GLAY_RUBY_BASE_SPACE;
      space.first = it->first;
      space.last = it->last;
      if ((r = add_base(f, space)) != GLAY_OK) {
        break;
      }
      continue;
    }
    segment_open(&sg);
    open = true;
    if (k == IT_BC) {
      sg.bc = it->first;
      sg.from = sg.to = i;
    }
    else {
      sg.from = i;
      sg.to = i + 1;
    }
  }
  f->env->a->free_fn(f->env->a->ctx, sg.levels);
  return r;
}

/* The last box of the run of internal ruby boxes from `first` (with the white space between them) that an anonymous ruby
   container wraps (2.2 step 2), among the siblings to `last` (to the end when NULL). */
static const GLAY_Box * run_end(const GLAY_InlineEnv * env, const GLAY_Box * first, const GLAY_Box * last) {
  const GLAY_Box * end = first;
  for (const GLAY_Box * k = first; k; k = k == last ? NULL : glay_box_next_sibling(k)) {
    if (internal(glay__ruby_role(env, k))) {
      end = k;
    }
    else if (!white_box(env, k)) {
      break;
    }
  }
  return end;
}

bool glay__ruby_nested(const GLAY_InlineEnv * env, const GLAY_Box * k, const GLAY_Box * last, const GLAY_Box ** end) {
  GLAY_RubyRole role = glay__ruby_role(env, k);
  if (role == GLAY_RUBY_CONTAINER) {
    *end = k;
    return true;
  }
  if (!internal(role)) {
    return false;
  }
  *end = run_end(env, k, last);
  return true;
}

bool glay__ruby_in_annotation(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  GLAY_RubyRole role = glay__ruby_role(env, glay_box_parent(box));
  return role == GLAY_RUBY_TEXT || role == GLAY_RUBY_TEXT_CONTAINER;
}

GLAY_Result glay__ruby_plan(const GLAY_InlineEnv * env, const GLAY_Box * ruby, const GLAY_Box * first, GLAY_RubyPlan * out,
    GLAY_Error * error) {
  Fix f;
  Items items;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  memset(&items, 0, sizeof items);
  f.env = env;
  f.plan = out;
  f.error = error;
  out->ruby = ruby;
  if (ruby) {
    out->first = glay_box_first_child(ruby);
    out->last = NULL;
    r = items_of(&f, out->first, NULL, &items);
  }
  else if (first && glay__ruby_principal(env, glay_box_parent(first))) {
    /* The anonymous ruby container of a principal box (CSS Ruby 1, 2.1.2): its children, all of them. */
    const GLAY_Box * last = first;
    if (first != glay_box_first_child(glay_box_parent(first))) {
      return fail(error, GLAY_ERR_INTERNAL, "A principal box's ruby begins after its first child", NULL);
    }
    while (glay_box_next_sibling(last)) {
      last = glay_box_next_sibling(last);
    }
    out->first = first;
    out->last = last;
    r = items_of(&f, first, last, &items);
  }
  else {
    /* 2.2 step 2: the consecutive misparented internal ruby boxes from `first`, with the white space between them. */
    out->first = first;
    out->last = run_end(env, first, NULL);
    r = items_of(&f, first, out->last, &items);
  }
  if (r == GLAY_OK) {
    space_fix(&items, false);
    r = segments_of(&f, &items);
  }
  items_free(&f, &items);
  return r;
}

GLAY_Result glay__ruby_plan_run(const GLAY_InlineEnv * env, const GLAY_Box * first, const GLAY_Box * last, GLAY_RubyPlan * out,
    GLAY_Error * error) {
  Fix f;
  Items items;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  memset(&items, 0, sizeof items);
  f.env = env;
  f.plan = out;
  f.error = error;
  out->first = first;
  out->last = last;
  r = items_of(&f, first, last, &items);
  if (r == GLAY_OK) {
    space_fix(&items, false);
    r = segments_of(&f, &items);
  }
  items_free(&f, &items);
  return r;
}

/* Whether `last` is `first` or one of its later siblings. */
static bool run_reaches(const GLAY_Box * first, const GLAY_Box * last) {
  for (const GLAY_Box * k = first; k; k = glay_box_next_sibling(k)) {
    if (k == last) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__ruby_plan_check(const GLAY_RubyPlan * plan, GLAY_Error * error) {
  if (!plan || (!plan->ruby && !plan->first)) {
    return fail(error, GLAY_ERR_INTERNAL, "A ruby plan names neither its container nor its first box", NULL);
  }
  if ((plan->base_count && !plan->bases) || (plan->annotation_count && !plan->annotations)) {
    return fail(error, GLAY_ERR_INTERNAL, "A ruby plan counts bases or annotations it does not hold", NULL);
  }
  if (!plan->ruby && plan->last && !run_reaches(plan->first, plan->last)) {
    return fail(error, GLAY_ERR_INTERNAL, "An anonymous ruby's run does not reach its last box", NULL);
  }
  for (size_t i = 0; i < plan->base_count; i++) {
    const GLAY_RubyBase * base = &plan->bases[i];
    switch (base->kind) {
    case GLAY_RUBY_BASE_EMPTY:
      break;
    case GLAY_RUBY_BASE_BOX:
      if (!base->first) {
        return fail(error, GLAY_ERR_INTERNAL, "A ruby base box in a ruby plan has no box", NULL);
      }
      break;
    case GLAY_RUBY_BASE_ANON:
    case GLAY_RUBY_BASE_SPACE:
      if (!base->first || !base->last || !run_reaches(base->first, base->last)) {
        return fail(error, GLAY_ERR_INTERNAL, "A ruby base's run in a ruby plan does not reach its last box", NULL);
      }
      break;
    default:
      return fail(error, GLAY_ERR_INTERNAL, "A ruby base in a ruby plan is of no known kind", NULL);
    }
  }
  for (size_t i = 0; i < plan->annotation_count; i++) {
    const GLAY_RubyAnnotation * a = &plan->annotations[i];
    if (a->base_first > a->base_last || a->base_last >= plan->base_count) {
      return fail(error, GLAY_ERR_INTERNAL, "A ruby annotation in a ruby plan spans bases the plan does not hold", NULL);
    }
    if (a->segment >= plan->segment_count) {
      return fail(error, GLAY_ERR_INTERNAL, "A ruby annotation in a ruby plan is in a segment the plan does not hold", NULL);
    }
    if (a->empty ? a->box || a->first || a->last || !a->container : !a->box && (!a->first || !a->last || !run_reaches(a->first, a->last))) {
      return fail(error, GLAY_ERR_INTERNAL, "An anonymous ruby annotation's run in a ruby plan does not reach its last box", NULL);
    }
  }
  return GLAY_OK;
}

void glay__ruby_plan_free(const GLAY_InlineEnv * env, GLAY_RubyPlan * plan) {
  env->a->free_fn(env->a->ctx, plan->bases);
  env->a->free_fn(env->a->ctx, plan->annotations);
  plan->bases = NULL;
  plan->annotations = NULL;
  plan->base_count = plan->base_cap = plan->annotation_count = plan->annotation_cap = 0;
}
