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
 * The layout context (context.h): box generation from the styled tree, the refusals it finds, the changes
 * the caller reports, and the entry into the run with each box's cached result (design.md §12).
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/layout/refusal.h>
#include <ghoti.io/layout/run.h>

#include "../core/box_internal.h"
#include "flow_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- node to box ---- */

typedef struct MapSlot {
  GLAY_Node node;
  GLAY_Box * box;
} MapSlot;

typedef struct Map {
  MapSlot * slots;
  size_t cap; /* a power of two, or 0 */
  size_t count;
} Map;

static size_t map_hash(GLAY_Node n, size_t cap) {
  uint64_t x = (uint64_t)(uintptr_t)n;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return (size_t)x & (cap - 1);
}

static void map_clear(const GLAY_Allocator * a, Map * m) {
  a->free_fn(a->ctx, m->slots);
  memset(m, 0, sizeof *m);
}

static bool map_put(const GLAY_Allocator * a, Map * m, GLAY_Node node, GLAY_Box * box) {
  if ((m->count + 1) * 2 > m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 64;
    MapSlot * s = (MapSlot *)a->calloc_fn(a->ctx, cap, sizeof *s);
    if (!s) {
      return false;
    }
    for (size_t i = 0; i < m->cap; i++) {
      if (m->slots[i].node) {
        size_t j = map_hash(m->slots[i].node, cap);
        while (s[j].node) {
          j = (j + 1) & (cap - 1);
        }
        s[j] = m->slots[i];
      }
    }
    a->free_fn(a->ctx, m->slots);
    m->slots = s;
    m->cap = cap;
  }
  {
    size_t j = map_hash(node, m->cap);
    while (m->slots[j].node && m->slots[j].node != node) {
      j = (j + 1) & (m->cap - 1);
    }
    if (!m->slots[j].node) {
      m->count++;
    }
    m->slots[j].node = node;
    m->slots[j].box = box;
  }
  return true;
}

static GLAY_Box * map_get(const Map * m, GLAY_Node node) {
  if (!m->cap || !node) {
    return NULL;
  }
  for (size_t j = map_hash(node, m->cap);; j = (j + 1) & (m->cap - 1)) {
    if (!m->slots[j].node) {
      return NULL;
    }
    if (m->slots[j].node == node) {
      return m->slots[j].box;
    }
  }
}

/* ---- the context ---- */

struct GLAY_Context {
  const GLAY_StyledTree * tree;
  const GMARK_CSS_Registry * registry;
  const GLAY_Allocator * a;
  GLAY_Limits limits;
  bool strict;
  GLAY_DocumentMode mode;
  GLAY_RefusedFn refused;
  void * refused_user;
  GLAY_FlowProps props;
  GLAY_RefusalCheck * check;
  /* The block modes, by fill quirk and by kind: a block box, one that establishes an independent formatting context,
     and the root's (independent, in the principal writing mode). */
  GLAY_BlockModeData block_data[3][3];
  GLAY_Mode block_modes[3][3], viewport_mode;
  GLAY_Mode marker_mode; /* a list item's ::marker box, which inline layout places (3.3); the block mode passes over it */
  GLAY_Counters * counters; /* box generation's counters and quote depth (counters.c) */

  GLAY_BoxTree * boxes; /* NULL until built, and after a failed build */
  bool root_is_html;    /* the root is an HTML html element, in quirks mode (§3.6 fills it) */
  GLAY_Node body;       /* the document's body element, in quirks mode (§3.7 fills it); NULL for none */
  GMARK_CSS_Flow icb_flow;
  Map map;
  bool rebuild;
  GLAY_Node * restyled;
  size_t restyled_count, restyled_cap;
  struct Frame * frames; /* box generation's walk: one per element whose children are being walked */
  size_t frame_cap;
  GLAY_Refusal * refusals; /* the reporting form's, of the current box tree */
  size_t refusal_count, refusal_cap;

  uint64_t box_builds;
  GLAY_BoxCounts retired; /* the counts of box trees already freed */
};

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
  return result;
}

GLAY_ContextOptions glay_context_options_default(void) {
  GLAY_ContextOptions o;
  memset(&o, 0, sizeof o);
  o.size = sizeof o;
  o.strict = true;
  return o;
}

/* Every box's style is a reference box generation took; free them, then the tree. */
static void free_boxes(GLAY_Context * c) {
  GLAY_Box * b;
  if (!c->boxes) {
    return;
  }
  b = glay_box_tree_root(c->boxes);
  while (b) {
    GLAY_Box * next;
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay_box_style(b)));
    next = glay_box_first_child(b);
    if (!next) {
      while (b && !glay_box_next_sibling(b)) {
        b = glay_box_parent(b);
      }
      next = b ? glay_box_next_sibling(b) : NULL;
    }
    b = next;
  }
  {
    GLAY_BoxCounts * n = glay__box_tree_counts(c->boxes);
    c->retired.layouts += n->layouts;
    c->retired.hits += n->hits;
  }
  glay_box_tree_destroy(c->boxes);
  c->boxes = NULL;
  map_clear(c->a, &c->map);
  c->refusal_count = 0;
}

/* A list item's ::marker box is placed against its first line box, or inline at the start of its contents (CSS Lists 3,
   3.5): inline layout's (3.3). Box generation reports it, and the block mode lays the list item out as if it were absent,
   so this mode is never run; it fails if it is. */
static GLAY_Result marker_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return fail(error, GLAY_ERR_INTERNAL, "A list marker was laid out, which inline layout (3.3) builds", "::marker");
}

static void marker_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  (void)local;
}

GLAY_Result glay_context_create(const GLAY_ContextOptions * options, GLAY_Context ** out, GLAY_Error * error) {
  GLAY_Context * c;
  const GLAY_Allocator * a;
  GLAY_Result r;
  if (!options || !out) {
    return fail(error, GLAY_ERR_INVALID, "A context needs options and somewhere to go", options ? "out" : "options");
  }
  if (options->size < offsetof(GLAY_ContextOptions, mode) + sizeof(options->mode)) {
    return fail(error, GLAY_ERR_INVALID, "The options' size is smaller than the struct as first published", "size");
  }
  if (!options->tree) {
    return fail(error, GLAY_ERR_INVALID, "A context needs a styled tree", "tree");
  }
  if (!options->registry) {
    return fail(error, GLAY_ERR_INVALID, "A context needs the registry its styles are computed with", "registry");
  }
  if (!options->strict && !options->refused) {
    return fail(error, GLAY_ERR_INVALID, "The reporting form needs a callback for its refusals", "refused");
  }
  if ((int)options->mode < (int)GLAY_DOCUMENT_NO_QUIRKS || (int)options->mode > (int)GLAY_DOCUMENT_QUIRKS) {
    return fail(error, GLAY_ERR_INVALID, "The document mode is outside the enumeration", "mode");
  }
  if ((r = glay_styled_tree_check(options->tree, error)) != GLAY_OK) {
    return r;
  }
  if (options->mode == GLAY_DOCUMENT_QUIRKS && !glay_styled_tree_has(options->tree, GLAY_STYLED_CB_HTML_NAME)) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "Quirks mode's quirks name the html and body elements, and the tree cannot",
        "html_name");
  }
  a = options->allocator ? options->allocator : glay_allocator_default();
  c = (GLAY_Context *)a->calloc_fn(a->ctx, 1, sizeof *c);
  if (!c) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making a context", NULL);
  }
  c->a = a;
  c->tree = options->tree;
  c->registry = options->registry;
  c->strict = options->strict;
  c->mode = options->mode;
  c->refused = options->refused;
  c->refused_user = options->refused_user;
  if ((r = glay_limits_resolve(options->limits, &c->limits, error)) != GLAY_OK ||
      (r = glay__flow_props_init(&c->props, c->registry, error)) != GLAY_OK ||
      (r = glay_refusal_check_create(c->registry, a, &c->check, error)) != GLAY_OK) {
    a->free_fn(a->ctx, c);
    return r;
  }
  if ((r = glay__counters_create(a, &c->counters, error)) != GLAY_OK) {
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return r;
  }
  for (int f = 0; f < 3; f++) {
    static const char * const names[3][3] = {
        {"block", "flow-root", "root"},
        {"block (the html element fills the viewport)", "flow-root (the html element fills the viewport)",
            "root (the html element fills the viewport)"},
        {"block (the body element fills the html element)", "flow-root (the body element fills the html element)",
            "root (the body element fills the html element)"},
    };
    for (int i = 0; i < 3; i++) {
      c->block_data[f][i].props = &c->props;
      c->block_data[f][i].independent = i >= 1;
      c->block_data[f][i].principal = i == 2;
      c->block_data[f][i].quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
      c->block_data[f][i].fill = (GLAY_FillQuirk)f;
      c->block_modes[f][i].name = names[f][i];
      c->block_modes[f][i].step = glay__block_step;
      c->block_modes[f][i].release = glay__block_release;
      c->block_modes[f][i].ctx = &c->block_data[f][i];
    }
  }
  c->viewport_mode.name = "initial containing block";
  c->viewport_mode.step = glay__viewport_step;
  c->viewport_mode.release = glay__viewport_release;
  c->viewport_mode.ctx = &c->props;
  c->marker_mode.name = "list marker";
  c->marker_mode.step = marker_step;
  c->marker_mode.release = marker_release;
  c->rebuild = true;
  *out = c;
  return GLAY_OK;
}

void glay_context_destroy(GLAY_Context * c) {
  if (!c) {
    return;
  }
  free_boxes(c);
  glay_refusal_check_destroy(c->check);
  glay__counters_destroy(c->counters);
  c->a->free_fn(c->a->ctx, c->restyled);
  c->a->free_fn(c->a->ctx, c->frames);
  c->a->free_fn(c->a->ctx, c->refusals);
  c->a->free_fn(c->a->ctx, c);
}

GLAY_ContextStats glay_context_stats(const GLAY_Context * c) {
  GLAY_ContextStats s;
  memset(&s, 0, sizeof s);
  if (c) {
    s.box_builds = c->box_builds;
    s.layouts = c->retired.layouts;
    s.cache_hits = c->retired.hits;
    if (c->boxes) {
      const GLAY_BoxCounts * n = glay__box_tree_counts(c->boxes);
      s.layouts += n->layouts;
      s.cache_hits += n->hits;
    }
  }
  return s;
}

/* ---- refusals ---- */

/* One refusal: the strict form fails with it; the reporting form keeps it (reported at each layout). */
static GLAY_Result refuse(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  if (c->strict) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "The tree uses a feature a later Build Order step builds", feature);
  }
  if (c->refusal_count == c->refusal_cap) {
    size_t cap = c->refusal_cap ? c->refusal_cap * 2 : 16;
    GLAY_Refusal * grown = (GLAY_Refusal *)c->a->realloc_fn(c->a->ctx, c->refusals, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a refusal", NULL);
    }
    c->refusals = grown;
    c->refusal_cap = cap;
  }
  c->refusals[c->refusal_count].node = node;
  c->refusals[c->refusal_count].pseudo = pseudo;
  c->refusals[c->refusal_count].feature = feature;
  c->refusals[c->refusal_count].step = step;
  c->refusal_count++;
  return GLAY_OK;
}

typedef struct LedgerWalk {
  GLAY_Context * c;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  GLAY_Result status;
  GLAY_Error * error;
} LedgerWalk;

/* A ledger refusal of a layout property. An inline property is layout-inline's, decided where a paragraph is
   built (step 3.3); a block box with no inline content reads none of them. */
static bool ledger_refused(void * user, const GLAY_PropertyEntry * e) {
  LedgerWalk * w = (LedgerWalk *)user;
  if (e->role != GLAY_PROPERTY_LAYOUT) {
    return true;
  }
  w->status = refuse(w->c, w->node, w->pseudo, e->name, e->steps, w->error);
  return w->status == GLAY_OK;
}

/* ---- box generation ---- */

typedef struct Made {
  bool makes_box;
  bool contents; /* `display: contents`: no box, and its children (a pseudo-element's content) stand in its place */
  bool list_item; /* the box is a list item (CSS Lists 3, 2) */
  const GLAY_Mode * mode;
  GMARK_CSS_Computed_Style * style; /* a reference, when a box is made or for contents */
  uint64_t version;
} Made;

/* A box's used flow: the root's is the principal writing mode (CSS Writing Modes 4, 8), every other box's its own. */
static GMARK_CSS_Flow box_flow(const GLAY_Context * c, const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box);
  if (parent && glay_box_anonymous(parent) && !glay_box_parent(parent)) {
    return c->icb_flow;
  }
  return gmark_css_computed_flow((const GMARK_CSS_Computed_Style *)glay_box_style(box));
}

/* What an element, or one of its pseudo-elements, generates, with its refusals: the one predicate both the build and a
   restyle use. `parent_flow` is the used flow of the box its box would go into (NULL for the root). */
static GLAY_Result element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Flow * parent_flow,
    bool is_root, GLAY_FillQuirk fill, Made * out, GLAY_Error * error) {
  static const struct {
    int axis; /* index into the sizes read below */
    const char * feature;
  } sizes[] = {
      {0, "width: an intrinsic size"},     {1, "height: an intrinsic size"},     {2, "min-width: an intrinsic size"},
      {3, "min-height: an intrinsic size"}, {4, "max-width: an intrinsic size"}, {5, "max-height: an intrinsic size"},
  };
  GMARK_CSS_Property_Id ids[6];
  GMARK_CSS_Computed_Style * style = NULL;
  const GMARK_CSS_Value * content = NULL;
  uint64_t version = 0;
  GLAY_DisplayRead display;
  bool independent = false;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if ((r = c->tree->style(c->tree->user, n, pseudo, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (!style) {
    if (pseudo != GLAY_PSEUDO_NONE) {
      return GLAY_OK; /* the element originates no such pseudo-element */
    }
    return fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if (pseudo != GLAY_PSEUDO_NONE) {
    /* CSS Generated Content 3: `none`, and `normal`, which computes to `none` on ::before and ::after, generate no box
       whatever the display. */
    content = gmark_css_computed_root(style, c->props.content);
    if (!content) {
      r = fail(error, GLAY_ERR_INTERNAL, "markup has no computed content for a pseudo-element", "content");
      goto done;
    }
    if (glay__is_keyword(content, "none") || glay__is_keyword(content, "normal")) {
      goto done;
    }
  }
  if ((r = glay__read_display(&c->props, style, &display, error)) != GLAY_OK) {
    goto done;
  }
  if (display.kind == GLAY_DISPLAY_NONE) {
    goto done;
  }
  if (display.kind == GLAY_DISPLAY_REFUSED) {
    r = refuse(c, n, pseudo, display.feature, display.step, error);
    goto done;
  }
  if (display.kind == GLAY_DISPLAY_CONTENTS && is_root) {
    /* CSS Display 3, the root element's principal box: `contents` computes to `block` there. */
    r = fail(error, GLAY_ERR_INTERNAL, "markup computed display: contents on the root, where it is block", "display");
    goto done;
  }
  if (pseudo == GLAY_PSEUDO_NONE) {
    /* CSS Generated Content 3: on an element, `normal` computes to `contents` and a content list has no effect, but a
       single image makes the element replaced, its own contents generating no boxes. */
    const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.content);
    const GMARK_CSS_Value * first = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count ? &v->children[0] : NULL;
    if (first && first->kind == GMARK_CSS_VAL_LIST && first->child_count == 1) {
      first = &first->children[0];
    }
    if (first && (first->kind == GMARK_CSS_VAL_URL || glay__content_function(first) == GLAY_CONTENT_FN_IMAGE)) {
      r = refuse(c, n, GLAY_PSEUDO_NONE, "replaced element (content: an image)", "3.4", error);
      goto done;
    }
  }
  if (pseudo == GLAY_PSEUDO_NONE && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_REPLACED)) {
    /* Before `contents`: `contents` computes to `none` on a replaced element (CSS Display 3, Appendix B), so one that
       arrives here is refused as replaced, never unboxed. */
    bool replaced = false;
    GLAY_Replaced measured;
    memset(&measured, 0, sizeof measured);
    measured.size = sizeof measured;
    if ((r = c->tree->replaced(c->tree->user, n, &replaced, &measured, error)) != GLAY_OK) {
      goto done;
    }
    if (replaced) {
      r = refuse(c, n, GLAY_PSEUDO_NONE, "replaced element", "3.4", error);
      goto done;
    }
  }
  if (display.kind == GLAY_DISPLAY_CONTENTS) {
    /* CSS Display 3, box generation: no box, replaced by its contents (for an element, its children and its ::before
       and ::after, which the walk generates; for a pseudo-element, its content). Its own box properties apply to no
       box, so neither they nor its flow are read. */
    out->contents = true;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  if (parent_flow) {
    GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
    if (flow.writing_mode != parent_flow->writing_mode) {
      /* CSS Writing Modes 4, 3.1: a block container whose writing mode is not its parent box's establishes an
         independent block formatting context (the text makes its inner display type flow-root; markup, like both
         pinned browsers, leaves the computed display as it is, so it is applied here). */
      independent = true;
      if (gmark_css_flow_axis(&flow, true) != gmark_css_flow_axis(parent_flow, true)) {
        /* An orthogonal flow (7.3): its inline size is sized in its own writing mode against the containing block's
           block size. An automatic one is fit-content, from its min-content and max-content sizes (7.3.2), and a
           percentage one is automatic where that block size is not definite: both are intrinsic sizing's (3.5). */
        GLAY_SizeValue sv;
        GLAY_Unit ignored;
        GLAY_LengthKind kind = GLAY_LENGTH_NEEDS_BASIS;
        bool clamped = false;
        if ((r = glay__read_size(style, glay__axis_property(&c->props, &flow, true, 0), &sv, error)) != GLAY_OK) {
          goto done;
        }
        if (sv.kind == GLAY_SV_LENGTH &&
            (r = glay_length_resolve(sv.value, NULL, &ignored, &kind, &clamped, error)) != GLAY_OK) {
          goto done;
        }
        if (sv.kind != GLAY_SV_LENGTH || kind != GLAY_LENGTH_RESOLVED) {
          r = refuse(c, n, pseudo, "orthogonal flow: an automatic or percentage inline size", "3.5", error);
          goto done;
        }
      }
    }
  }
  ids[0] = c->props.width;
  ids[1] = c->props.height;
  ids[2] = c->props.min_width;
  ids[3] = c->props.min_height;
  ids[4] = c->props.max_width;
  ids[5] = c->props.max_height;
  for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
    GLAY_SizeValue sv;
    if ((r = glay__read_size(style, ids[sizes[i].axis], &sv, error)) != GLAY_OK) {
      goto done;
    }
    if (sv.kind == GLAY_SV_REFUSED && (r = refuse(c, n, pseudo, sizes[i].feature, "3.5", error)) != GLAY_OK) {
      goto done;
    }
  }
  {
    LedgerWalk w;
    w.c = c;
    w.node = n;
    w.pseudo = pseudo;
    w.status = GLAY_OK;
    w.error = error;
    if ((r = glay_refusal_check_style(c->check, style, ledger_refused, &w, NULL, error)) != GLAY_OK) {
      goto done;
    }
    if ((r = w.status) != GLAY_OK) {
      goto done;
    }
  }
  if (pseudo != GLAY_PSEUDO_NONE && display.list_item) {
    /* A ::before or ::after list item has a ::before::marker or ::after::marker, which the styled tree cannot name yet;
       a marker is inline layout's to place. */
    r = refuse(c, n, pseudo, "display: list-item on ::before or ::after", "3.3", error);
    goto done;
  }
  out->makes_box = true;
  out->list_item = display.list_item;
  /* Quirks Mode Standard §3.7 applies to a body that is not inline-level, absolutely positioned, floated or a
     column spanner: here every box is block-level, and `position`, `float` and `column-span` are refused by the
     ledger unless initial (a refused value reads as its initial value), so the conditions hold. The step that builds
     each of them adds its condition here (design.md §12). */
  out->mode = &c->block_modes[fill][is_root ? 2 : (independent || display.kind == GLAY_DISPLAY_FLOW_ROOT) ? 1 : 0];
  out->style = style;
  out->version = version;
  return GLAY_OK;
done:
  gmark_css_computed_free(style);
  return r;
}

/* Text in a block container: nothing when it is all collapsible white space, which generates no box (CSS 2
   §9.2.2.1; CSS Text 3, 4.1.1: collapsible spaces at a line's start are removed, and a line box with nothing
   in it is not there, §9.4.2). Anything else is inline content, step 3.3's. */
static GLAY_Result text(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * container, GLAY_Error * error) {
  const char * s = NULL;
  size_t len = 0;
  uint64_t version = 0;
  bool white = true;
  const GMARK_CSS_Value * collapse;
  GLAY_Result r = c->tree->text(c->tree->user, n, &s, &len, &version, error);
  if (r != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < len && white; i++) {
    /* The document white space characters (CSS Text 3, 4): space, tab, and the segment breaks (line feed;
       a carriage return is treated as a space). */
    white = s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r';
  }
  collapse = gmark_css_computed_root(container, c->props.white_space_collapse);
  if (!collapse) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed white-space-collapse", "white-space-collapse");
  }
  if (white && (glay__is_keyword(collapse, "collapse") || glay__is_keyword(collapse, "discard"))) {
    return GLAY_OK;
  }
  return refuse(c, n, GLAY_PSEUDO_NONE, "inline content", "3.3", error);
}

static GLAY_Result append(GLAY_Context * c, GLAY_Box * parent, GLAY_Node n, GLAY_Pseudo pseudo, const Made * made,
    GLAY_Box ** out, GLAY_Error * error) {
  GLAY_BoxInit init;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.node = n;
  init.pseudo = pseudo;
  init.mode = made->mode;
  init.style = made->style;
  init.style_version = made->version;
  if ((r = glay_box_tree_append(c->boxes, parent, &init, out, error)) != GLAY_OK) {
    gmark_css_computed_free(made->style);
    return r;
  }
  /* The map finds an element's own box; a pseudo-element's box is found through it. */
  if (pseudo == GLAY_PSEUDO_NONE && !map_put(c->a, &c->map, n, *out)) {
    return fail(error, GLAY_ERR_OOM, "Out of memory indexing a box by its node", NULL);
  }
  return GLAY_OK;
}

/* One element whose children the walk is in: they go into `box`, which is the element's own, or for `display: contents`
   the box its own children would have gone into (then `contents` is the element's style, a reference). */
typedef struct Frame {
  GLAY_Node node;
  GLAY_Box * box;
  GMARK_CSS_Computed_Style * contents;
  bool list_item; /* the element is a list item, so it has a ::marker (CSS Lists 3, 3.1) */
} Frame;

static GLAY_Result push(GLAY_Context * c, size_t count, GLAY_Node node, GLAY_Box * box, GMARK_CSS_Computed_Style * contents,
    bool list_item, GLAY_Error * error) {
  /* The depth counts the initial containing block and every element walked into, `display: contents` ones too: the
     limit bounds the walk's stack as well as the box tree. */
  if ((uint64_t)count + 2 > c->limits.max_depth) {
    return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (count == c->frame_cap) {
    size_t cap = c->frame_cap ? c->frame_cap * 2 : 64;
    Frame * grown = (Frame *)c->a->realloc_fn(c->a->ctx, c->frames, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory walking the tree", NULL);
    }
    c->frames = grown;
    c->frame_cap = cap;
  }
  c->frames[count].node = node;
  c->frames[count].box = box;
  c->frames[count].contents = contents;
  c->frames[count].list_item = list_item;
  return GLAY_OK;
}

static GLAY_Result gen_refuse(void * user, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  return refuse((GLAY_Context *)user, node, pseudo, feature, step, error);
}

/* The ::marker of the list item of frame `count - 1` (CSS Lists 3, 3): its first child, before its ::before. Only
   text-combine-upright, unicode-bidi, direction, content and the animation and transition properties apply to a marker
   box (3.1.1), so neither its display nor its counter properties are read, nor is its style checked against the ledger.
   It is placed against the list item's first line box, or inline (3.5), which inline layout builds: the box is
   generated, its text resolved, its placement refused, and the block mode lays the list item out as if it were not
   there. */
static GLAY_Result marker(GLAY_Context * c, size_t count, GLAY_GenContent * g, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  const GMARK_CSS_Value * position;
  GLAY_Box * b = NULL;
  bool nonempty = false;
  Made made;
  GLAY_Result r = c->tree->style(c->tree->user, f->node, GLAY_PSEUDO_MARKER, &style, &version, error);
  if (r != GLAY_OK || !style) {
    return r;
  }
  if (!glay__marker_generates(&c->props, style, g->originating)) {
    gmark_css_computed_free(style);
    return GLAY_OK;
  }
  position = gmark_css_computed_root(g->originating, c->props.list_style_position);
  if (!position) {
    gmark_css_computed_free(style);
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed list-style-position", "list-style-position");
  }
  if ((r = refuse(c, f->node, GLAY_PSEUDO_MARKER,
           glay__is_keyword(position, "inside") ? "::marker (list-style-position: inside)" : "::marker (list-style-position: outside)",
           "3.3", error)) != GLAY_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  if ((uint64_t)count + 2 > c->limits.max_depth) {
    gmark_css_computed_free(style);
    return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  memset(&made, 0, sizeof made);
  made.makes_box = true;
  made.mode = &c->marker_mode;
  made.style = style;
  made.version = version;
  if ((r = append(c, f->box, f->node, GLAY_PSEUDO_MARKER, &made, &b, error)) != GLAY_OK) {
    return r;
  }
  g->style = style;
  g->box = b;
  g->applies = false;
  return glay__counters_pseudo(c->counters, &c->props, g, &nonempty, error);
}

/* The ::marker, ::before or ::after of the element of frame `count - 1`: a box at the start or end of the box that frame's
   children go into, which for a `display: contents` element is the box its own would have gone into (CSS Display 3,
   box generation). A pseudo-element's content is inline, so nothing is walked inside its box; its text is resolved
   here, with its counters (counters.c). */
static GLAY_Result generated(GLAY_Context * c, size_t count, GLAY_Pseudo pseudo, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  GLAY_GenContent g;
  GLAY_Box * b = NULL;
  GMARK_CSS_Flow pf;
  bool nonempty = false;
  Made made;
  GLAY_Result r;
  memset(&g, 0, sizeof g);
  g.node = f->node;
  g.pseudo = pseudo;
  g.originating = f->contents ? f->contents : (const GMARK_CSS_Computed_Style *)glay_box_style(f->box);
  g.refuse = gen_refuse;
  g.user = c;
  if (pseudo == GLAY_PSEUDO_MARKER) {
    return marker(c, count, &g, error);
  }
  pf = box_flow(c, f->box);
  if ((r = element(c, f->node, pseudo, &pf, false, GLAY_FILL_NONE, &made, error)) != GLAY_OK) {
    return r;
  }
  if (made.contents) {
    /* `display: contents` on the pseudo-element: no box, so its counter properties take no effect (CSS Lists 3, 4.4.3),
       and its content stands in its place, inline content in the box its own would have gone into. */
    g.style = made.style;
    r = glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
    if (r == GLAY_OK && nonempty) {
      r = refuse(c, f->node, pseudo, "inline content", "3.3", error);
    }
    gmark_css_computed_free(made.style);
    return r;
  }
  if (!made.makes_box) {
    return GLAY_OK;
  }
  if ((uint64_t)count + 2 > c->limits.max_depth) {
    gmark_css_computed_free(made.style);
    return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if ((r = append(c, f->box, f->node, pseudo, &made, &b, error)) != GLAY_OK) {
    return r;
  }
  g.style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  g.applies = true;
  g.box = b;
  if ((r = glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error)) != GLAY_OK) {
    return r;
  }
  /* Its text is inline content in its box, as a text node's is. */
  return nonempty ? refuse(c, f->node, pseudo, "inline content", "3.3", error) : GLAY_OK;
}

/* The walk has just pushed frame `count - 1`: its element's counters (when it generates a box), then its ::marker and
   ::before. */
static GLAY_Result enter(GLAY_Context * c, size_t count, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  GLAY_Result r = glay__counters_element(c->counters, &c->props,
      f->contents ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_style(f->box), f->list_item, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (f->list_item && (r = generated(c, count, GLAY_PSEUDO_MARKER, error)) != GLAY_OK) {
    return r;
  }
  return generated(c, count, GLAY_PSEUDO_BEFORE, error);
}

/* A pre-order walk of the styled tree below the root, on an explicit stack. */
static GLAY_Result walk(GLAY_Context * c, GLAY_Node root, GLAY_Box * root_box, bool root_list_item, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  size_t count = 0;
  GLAY_Node n;
  Made made;
  GLAY_Result r = push(c, count, root, root_box, NULL, root_list_item, error);
  if (r != GLAY_OK) {
    return r;
  }
  count = 1;
  if ((r = enter(c, count, error)) != GLAY_OK) {
    goto fail;
  }
  n = t->first_child(t->user, root);
  while (count) {
    Frame * f = &c->frames[count - 1];
    if (!n) {
      if ((r = generated(c, count, GLAY_PSEUDO_AFTER, error)) != GLAY_OK) {
        goto fail;
      }
      glay__counters_close(c->counters);
      n = t->next_sibling(t->user, f->node);
      gmark_css_computed_free(f->contents);
      count--;
      if (count == 0) {
        break;
      }
      continue;
    }
    switch (t->kind(t->user, n)) {
    case GLAY_NODE_TEXT:
      /* A text node's style is its parent element's, which is the frame's element. */
      r = text(c, n, f->contents ? f->contents : (const GMARK_CSS_Computed_Style *)glay_box_style(f->box), error);
      if (r != GLAY_OK) {
        goto fail;
      }
      n = t->next_sibling(t->user, n);
      break;
    case GLAY_NODE_ELEMENT: {
      GLAY_Box * b = NULL;
      /* The containing block, against whose flow the element's is checked, is the box its own box goes into. */
      GMARK_CSS_Flow pf = box_flow(c, f->box);
      if ((r = element(c, n, GLAY_PSEUDO_NONE, &pf, false, n == c->body ? GLAY_FILL_BODY : GLAY_FILL_NONE, &made, error)) !=
          GLAY_OK) {
        goto fail;
      }
      if (made.contents) {
        if ((r = push(c, count, n, f->box, made.style, false, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        count++;
        if ((r = enter(c, count, error)) != GLAY_OK) {
          goto fail;
        }
        n = t->first_child(t->user, n);
        break;
      }
      if (!made.makes_box) {
        n = t->next_sibling(t->user, n);
        break;
      }
      if ((uint64_t)count + 2 > c->limits.max_depth) {
        gmark_css_computed_free(made.style);
        r = fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
        goto fail;
      }
      if ((r = append(c, f->box, n, GLAY_PSEUDO_NONE, &made, &b, error)) != GLAY_OK) {
        goto fail;
      }
      if ((r = push(c, count, n, b, NULL, made.list_item, error)) != GLAY_OK) {
        goto fail;
      }
      count++;
      if ((r = enter(c, count, error)) != GLAY_OK) {
        goto fail;
      }
      n = t->first_child(t->user, n);
      break;
    }
    default:
      r = fail(error, GLAY_ERR_INVALID, "The tree gave a node of a kind that is not one", "kind");
      goto fail;
    }
  }
  return GLAY_OK;
fail:
  while (count) {
    gmark_css_computed_free(c->frames[--count].contents);
  }
  return r;
}

/* The principal writing mode (CSS Writing Modes 4, 8): the root's flow, except that when the root has an HTML body child
   whose display is not none, the root's used writing-mode and direction are the first such child's computed ones. The
   text lets text-orientation propagate too, and does not require it; it is left the root's. A tree without
   `html_name` has no HTML elements. Containment turns the propagation off; `contain` is refused until overflow and
   containment (3.6) build it, which add that condition here. */
static GLAY_Result principal(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * root_style, GMARK_CSS_Flow * out,
    GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const char * name;
  GLAY_Result r;
  *out = gmark_css_computed_flow(root_style);
  if (!glay_styled_tree_has(t, GLAY_STYLED_CB_HTML_NAME) || !(name = t->html_name(t->user, root)) || strcmp(name, "html") != 0) {
    return GLAY_OK;
  }
  for (GLAY_Node k = t->first_child(t->user, root); k; k = t->next_sibling(t->user, k)) {
    const char * kn;
    GMARK_CSS_Computed_Style * ks = NULL;
    uint64_t kv = 0;
    GLAY_DisplayRead d;
    if (t->kind(t->user, k) != GLAY_NODE_ELEMENT || !(kn = t->html_name(t->user, k)) || strcmp(kn, "body") != 0) {
      continue;
    }
    if ((r = t->style(t->user, k, GLAY_PSEUDO_NONE, &ks, &kv, error)) != GLAY_OK) {
      return r;
    }
    if (!ks) {
      return fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
    }
    if ((r = glay__read_display(&c->props, ks, &d, error)) != GLAY_OK) {
      gmark_css_computed_free(ks);
      return r;
    }
    if (d.kind != GLAY_DISPLAY_NONE) {
      GMARK_CSS_Flow bf = gmark_css_computed_flow(ks);
      out->writing_mode = bf.writing_mode;
      out->direction = bf.direction;
      gmark_css_computed_free(ks);
      return GLAY_OK;
    }
    gmark_css_computed_free(ks);
  }
  return GLAY_OK;
}

static GLAY_Result build(GLAY_Context * c, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_BoxInit init;
  GLAY_Box * icb = NULL, * root_box = NULL;
  GLAY_Node root;
  Made made;
  GLAY_Result r;
  free_boxes(c);
  c->box_builds++;
  if ((r = glay_box_tree_create(c->a, &c->limits, &c->boxes, error)) != GLAY_OK) {
    return r;
  }
  glay__box_tree_set_caching(c->boxes, true);
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = &c->viewport_mode;
  if ((r = glay_box_tree_append(c->boxes, NULL, &init, &icb, error)) != GLAY_OK) {
    return r;
  }
  memset(&c->icb_flow, 0, sizeof c->icb_flow);
  c->root_is_html = false;
  c->body = NULL;
  root = t->root(t->user);
  if (!root) {
    return GLAY_OK;
  }
  if (t->kind(t->user, root) != GLAY_NODE_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "The tree's root is not an element", "root");
  }
  if (c->mode == GLAY_DOCUMENT_QUIRKS) {
    /* Quirks Mode Standard 2.2: the document's body element is the first child of the document element that is a
       body element, when the document element is an html element. */
    const char * name = t->html_name(t->user, root);
    c->root_is_html = name && strcmp(name, "html") == 0;
    for (GLAY_Node k = c->root_is_html ? t->first_child(t->user, root) : NULL; k && !c->body; k = t->next_sibling(t->user, k)) {
      if (t->kind(t->user, k) == GLAY_NODE_ELEMENT) {
        const char * kn = t->html_name(t->user, k);
        if (kn && strcmp(kn, "body") == 0) {
          c->body = k;
        }
      }
    }
  }
  if ((r = element(c, root, GLAY_PSEUDO_NONE, NULL, true, c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE, &made, error)) !=
      GLAY_OK) {
    return r;
  }
  if (!made.makes_box) {
    /* The root generates no box: the initial containing block is empty, in its writing mode all the same. */
    GMARK_CSS_Computed_Style * s = NULL;
    uint64_t v = 0;
    if ((r = t->style(t->user, root, GLAY_PSEUDO_NONE, &s, &v, error)) != GLAY_OK) {
      return r;
    }
    r = principal(c, root, s, &c->icb_flow, error);
    gmark_css_computed_free(s);
    return r;
  }
  if ((r = principal(c, root, made.style, &c->icb_flow, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
    return r;
  }
  if ((r = append(c, icb, root, GLAY_PSEUDO_NONE, &made, &root_box, error)) != GLAY_OK) {
    return r;
  }
  glay__counters_reset(c->counters);
  if ((r = walk(c, root, root_box, made.list_item, error)) != GLAY_OK) {
    return r;
  }
  return glay__counters_finish(c->counters, error);
}

/* Whether two computed values are the same value: kind, keyword or text, number, unit and parts. */
static bool values_equal(const GMARK_CSS_Value * a, const GMARK_CSS_Value * b) {
  if (!a || !b) {
    return a == b;
  }
  if (a->kind != b->kind || a->number != b->number || a->unit != b->unit || a->child_count != b->child_count ||
      a->text.length != b->text.length || (a->text.length && memcmp(a->text.data, b->text.data, a->text.length) != 0)) {
    return false;
  }
  for (size_t i = 0; i < a->child_count; i++) {
    if (!values_equal(&a->children[i], &b->children[i])) {
      return false;
    }
  }
  return true;
}

static bool flows_equal(const GMARK_CSS_Flow * a, const GMARK_CSS_Flow * b) {
  return a->writing_mode == b->writing_mode && a->direction == b->direction && a->text_orientation == b->text_orientation;
}

/* A restyled element whose boxes are unchanged keeps its box with the new style; anything else rebuilds. */
static GLAY_Result restyle(GLAY_Context * c, GLAY_Node n, bool * rebuild, GLAY_Error * error) {
  GLAY_Box * box = map_get(&c->map, n);
  GLAY_Box * parent;
  const GMARK_CSS_Computed_Style * old;
  const GMARK_CSS_Computed_Style * parent_style;
  const GMARK_CSS_Value * a, * b;
  GMARK_CSS_Flow fo, fn, pflow;
  Made made;
  size_t kept = 0;
  GLAY_Result r;
  if (!box) {
    *rebuild = true; /* an element with no box may now generate one */
    return GLAY_OK;
  }
  parent = glay_box_parent(box);
  parent_style = glay_box_anonymous(parent) ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_style(parent);
  /* The element's refusals are found again. */
  for (size_t i = 0; i < c->refusal_count; i++) {
    if (c->refusals[i].node != n) {
      c->refusals[kept++] = c->refusals[i];
    }
  }
  c->refusal_count = kept;
  if (parent_style && !glay_box_parent(glay_box_parent(parent))) {
    /* A child of the root: if it is the body, its writing mode or direction may be the principal one, which every box
       is checked against, so a change of it rebuilds. */
    GMARK_CSS_Flow now;
    if ((r = principal(c, glay_box_node(parent), parent_style, &now, error)) != GLAY_OK) {
      return r;
    }
    if (!flows_equal(&now, &c->icb_flow)) {
      *rebuild = true;
      return GLAY_OK;
    }
  }
  if (parent_style) {
    pflow = box_flow(c, parent);
  }
  if ((r = element(c, n, GLAY_PSEUDO_NONE, parent_style ? &pflow : NULL, parent_style == NULL,
           parent_style == NULL ? (c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE)
                                : (n == c->body ? GLAY_FILL_BODY : GLAY_FILL_NONE),
           &made, error)) != GLAY_OK) {
    return r;
  }
  if (!made.makes_box || made.mode != glay_box_mode(box)) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  /* Counters: a change of what the element does to them, or of whether it is a list item (which increments list-item
     and has a ::marker), changes generated text anywhere after it, so it rebuilds. */
  {
    const GMARK_CSS_Computed_Style * was = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
    const GMARK_CSS_Property_Id ids[3] = {c->props.counter_reset, c->props.counter_increment, c->props.counter_set};
    GLAY_DisplayRead d;
    bool same = true;
    if ((r = glay__read_display(&c->props, was, &d, error)) != GLAY_OK) {
      gmark_css_computed_free(made.style);
      return r;
    }
    for (size_t i = 0; i < 3 && same; i++) {
      same = values_equal(gmark_css_computed_root(was, ids[i]), gmark_css_computed_root(made.style, ids[i]));
    }
    if (!same || d.list_item != made.list_item) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* Its ::marker, ::before and ::after, found again: a pseudo-element box that is there, or would be now, rebuilds,
     because the style change that reached the element may be one of theirs. */
  {
    const GLAY_Box * first = glay_box_first_child(box);
    bool had = false;
    for (const GLAY_Box * k = first; k; k = glay_box_next_sibling(k)) {
      had = had || glay_box_pseudo(k) != GLAY_PSEUDO_NONE;
    }
    if (!had && made.list_item) {
      GMARK_CSS_Computed_Style * ms = NULL;
      uint64_t mv = 0;
      if ((r = c->tree->style(c->tree->user, n, GLAY_PSEUDO_MARKER, &ms, &mv, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      had = ms && glay__marker_generates(&c->props, ms, made.style);
      gmark_css_computed_free(ms);
    }
    for (int i = 0; i < 2 && !had; i++) {
      Made pm;
      GMARK_CSS_Flow own = parent_style ? gmark_css_computed_flow(made.style) : c->icb_flow;
      if ((r = element(c, n, i ? GLAY_PSEUDO_AFTER : GLAY_PSEUDO_BEFORE, &own, false, GLAY_FILL_NONE, &pm, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      gmark_css_computed_free(pm.style);
      had = pm.makes_box;
    }
    if (had) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* What box generation read for this element's children: the flow (their writing-mode and, under the root,
     their direction are checked against it, and the root's is the initial containing block's) and
     white-space-collapse (their white space). */
  old = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  fo = gmark_css_computed_flow(old);
  fn = gmark_css_computed_flow(made.style);
  a = gmark_css_computed_root(old, c->props.white_space_collapse);
  b = gmark_css_computed_root(made.style, c->props.white_space_collapse);
  if (!flows_equal(&fo, &fn) || !a || !b || a->text.length != b->text.length ||
      memcmp(a->text.data, b->text.data, a->text.length) != 0) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(old));
  glay__box_set_style(box, made.style, made.version);
  glay__box_cache_drop_up(box);
  return GLAY_OK;
}

GLAY_Result glay_context_changed(GLAY_Context * c, const GLAY_Change * changes, size_t count, GLAY_Error * error) {
  size_t styled = 0;
  GLAY_Result r;
  if (!c || (count && !changes)) {
    return fail(error, GLAY_ERR_INVALID, "Reporting changes needs a context and the changes", c ? "changes" : "context");
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = glay_change_check(c->tree, &changes[i], error)) != GLAY_OK) {
      return r;
    }
    if (changes[i].reasons == GLAY_CHANGE_STYLE) {
      styled++;
    }
  }
  if (styled > SIZE_MAX - c->restyled_count) {
    return fail(error, GLAY_ERR_OOM, "Too many restyled elements to keep", NULL);
  }
  if (c->restyled_count + styled > c->restyled_cap) {
    size_t cap = c->restyled_cap ? c->restyled_cap : 16;
    GLAY_Node * grown;
    while (cap < c->restyled_count + styled) {
      cap *= 2;
    }
    grown = (GLAY_Node *)c->a->realloc_fn(c->a->ctx, c->restyled, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping the restyled elements", NULL);
    }
    c->restyled = grown;
    c->restyled_cap = cap;
  }
  for (size_t i = 0; i < count; i++) {
    uint32_t why = changes[i].reasons;
    if (why == GLAY_CHANGE_STYLE) {
      c->restyled[c->restyled_count++] = changes[i].node;
    }
    else if (why != GLAY_CHANGE_ENVIRONMENT) {
      /* Text (white space or not), a child list, replaced content or a size given from outside: the boxes
         are generated again. An environment change drops nothing (the cache compares it). */
      c->rebuild = true;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay_context_layout(GLAY_Context * c, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_ConstraintSpace space;
  GLAY_LayoutResult * hit;
  GLAY_Box * icb;
  GLAY_Result r;
  if (!c || !env || !out) {
    return fail(error, GLAY_ERR_INVALID, "A layout needs a context, an environment and somewhere to put the result",
        !c ? "context" : !env ? "environment" : "out");
  }
  if (glay_unit_cmp(env->viewport_width, glay_unit_zero()) < 0 || glay_unit_cmp(env->viewport_height, glay_unit_zero()) < 0) {
    return fail(error, GLAY_ERR_INVALID, "The viewport's size is negative", "environment");
  }
  if (!c->rebuild && c->boxes) {
    bool rebuild = false;
    for (size_t i = 0; i < c->restyled_count && !rebuild; i++) {
      if ((r = restyle(c, c->restyled[i], &rebuild, error)) != GLAY_OK) {
        c->rebuild = true;
        c->restyled_count = 0;
        return r;
      }
    }
    c->rebuild = rebuild;
  }
  c->restyled_count = 0;
  if (c->rebuild || !c->boxes) {
    if ((r = build(c, error)) != GLAY_OK) {
      free_boxes(c);
      c->rebuild = true;
      return r;
    }
    c->rebuild = false;
  }
  for (size_t i = 0; i < c->refusal_count; i++) {
    c->refused(c->refused_user, &c->refusals[i]);
  }
  icb = glay_box_tree_root(c->boxes);
  glay_space_init(&space);
  space.flow = c->icb_flow;
  space.environment = env;
  if (gmark_css_flow_axis(&space.flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    space.available_inline.value = env->viewport_width;
    space.available_block.value = env->viewport_height;
  }
  else {
    space.available_inline.value = env->viewport_height;
    space.available_block.value = env->viewport_width;
  }
  space.available_inline.kind = GLAY_SIZE_DEFINITE;
  space.available_block.kind = GLAY_SIZE_DEFINITE;
  space.percent_inline = space.available_inline;
  space.percent_block = space.available_block;
  hit = glay__box_cached(icb);
  if (hit && glay_layout_result_admits(hit, &space)) {
    glay__box_tree_counts(c->boxes)->hits++;
    *out = glay_layout_result_ref(hit);
    return GLAY_OK;
  }
  return glay_layout(icb, &space, &c->limits, c->a, out, error);
}
