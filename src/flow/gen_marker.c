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
 * The generated content of the pseudo-elements (`content`: text, images, counters and leaders) and the ::marker of a list
 * item (design.md §12).
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/layout/run.h>

#include <ghoti.io/markup/css/css_style.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "page_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The computed font size of `style`, a length (the em a marker image's default object size is), unscaled: the default
   object size is multiplied by the effective zoom where it is used (replaced.c), as the 300px by 150px one is. */
static GLAY_Unit font_size_of(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, c->props.font_size));
  GLAY_Unit out = glay_unit_zero();
  GLAY_LengthKind kind;
  bool clamped = false;
  if (!v || glay_length_resolve(v, NULL, 1.0, &out, &kind, &clamped, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
    return glay_unit_zero();
  }
  return out;
}

GLAY_Result glay__gen_content_refuse(void * user, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  return glay__gen_refuse((GLAY_Context *)user, node, pseudo, feature, step, error);
}

/* The box the text of the pseudo-element being generated goes in: its own; in a flex or grid container the anonymous item
   open now, opened when none is ("each child text sequence is wrapped in an anonymous block container flex item", CSS
   Flexbox 1, 4; CSS Grid 2, 6). Text that is white space alone makes one too, as in both pinned browsers: the
   text sequences that are "not rendered" are those of text nodes. */
static GLAY_Result gen_target(GLAY_Context * c, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  if (c->gen_frame != SIZE_MAX) {
    return (r = glay__gen_leads_take(c, c->gen_frame, error)) != GLAY_OK ? r : glay__gen_inline_target(c, c->gen_frame, out, error);
  }
  if (c->gen_part) {
    /* The content of a part of a table is in an anonymous cell of it, and there is no cell when there is none. */
    if (!c->gen_anon) {
      r = glay__gen_table_gen_cell(c, &c->gen_anon, error);
    }
    *out = c->gen_anon;
    return r;
  }
  if (c->gen_flex && !c->gen_anon) {
    r = glay__gen_append_sharing(c, c->gen_box, NULL, GLAY_PSEUDO_NONE, &c->anon_mode, c->gen_style, c->gen_version, 0, &c->gen_anon, error);
  }
  *out = c->gen_flex ? c->gen_anon : c->gen_box;
  return r;
}

/* An image among the content of a flex or grid container's pseudo-element: "an inline anonymous replaced element" (CSS
   Generated Content 3, 2), an in-flow child of the container, so an item of its own, which ends the text sequence before
   it. It is anonymous, so its box has a style of its own, which holds none of the pseudo-element's box properties. */
static GLAY_Result gen_image_item(GLAY_Context * c, GLAY_BoxReplaced * rep, bool * made, GLAY_Error * error) {
  Made m;
  GLAY_Box * b = NULL, * parent = c->gen_box;
  GLAY_Result r;
  memset(&m, 0, sizeof m);
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_ANONYMOUS_STYLE)) {
    return glay__gen_refuse(c, c->gen_node, c->gen_pseudo,
        "generated content: an image in a flex or grid container, with no anonymous_style callback in the styled tree", "-", error);
  }
  if ((r = c->tree->anonymous_style(c->tree->user, c->gen_style, &m.style, error)) != GLAY_OK) {
    return r;
  }
  if (!m.style) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The styled tree gave an anonymous box no style", "anonymous_style");
  }
  m.mode = &c->block_modes[GLAY_FILL_NONE][1];
  m.version = c->gen_version;
  c->gen_anon = NULL;
  if (c->gen_frame != SIZE_MAX && (r = glay__gen_block_target(c, c->gen_frame, &parent, error)) != GLAY_OK) {
    gmark_css_computed_free(m.style);
    return r;
  }
  if ((r = glay__gen_append(c, parent, c->gen_node, c->gen_pseudo, &m, &b, error)) != GLAY_OK) {
    return r;
  }
  rep->content_style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(c->gen_style));
  if ((r = glay__box_set_replaced(b, rep, error)) != GLAY_OK) {
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(rep->content_style));
    return r;
  }
  *made = true;
  return GLAY_OK;
}

/* The box of an image among the text of a pseudo-element, whose style is `style`, in `parent`: an anonymous inline box, so that what is
   not inherited (`position`, `opacity`, `vertical-align`) is the pseudo-element's box's alone. A styled tree with no anonymous_style
   callback has the image share the style. `rep` is the box's, or released. */
static GLAY_Result image_box(GLAY_Context * c, GLAY_Box * parent, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    uint64_t version, GLAY_BoxReplaced * rep, GLAY_Box ** out, GLAY_Error * error) {
  Made m;
  GLAY_Result r;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_ANONYMOUS_STYLE)) {
    r = glay__gen_append_sharing(c, parent, node, pseudo, &c->inl.atomic_mode, style, version, 0, out, error);
    return r != GLAY_OK ? r : glay__box_set_replaced(*out, rep, error);
  }
  memset(&m, 0, sizeof m);
  if ((r = c->tree->anonymous_style(c->tree->user, style, &m.style, error)) != GLAY_OK) {
    return r;
  }
  if (!m.style) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The styled tree gave an anonymous box no style", "anonymous_style");
  }
  m.mode = &c->inl.atomic_mode;
  m.version = version;
  if ((r = glay__gen_append(c, parent, node, pseudo, &m, out, error)) != GLAY_OK) {
    return r;
  }
  rep->content_style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  if ((r = glay__box_set_replaced(*out, rep, error)) != GLAY_OK) {
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(rep->content_style));
  }
  return r;
}

/* An image of the content of the pseudo-element being generated (`c->gen_*`), or its marker image: an anonymous inline
   replaced element in its box (CSS Generated Content 3, 2; CSS Lists 3, 3.2), sized by its natural size, else the default
   object size, 300px by 150px, or 1em square for a marker image (CSS Lists 3, 3.3). An invalid image makes none. */
static GLAY_Result gen_image(void * user, const GMARK_CSS_Value * image, bool marker, bool * made, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Replaced m;
  GLAY_BoxReplaced rep;
  GLAY_Box * b = NULL, * parent = NULL;
  bool valid = true;
  GLAY_Result r;
  *made = false;
  c->gen_images++; /* an invalid image is counted: the ordinal is its place among the content's images */
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  if ((r = c->tree->image(c->tree->user, c->gen_node, c->gen_pseudo, image, &valid, &m, error)) != GLAY_OK) {
    return r;
  }
  if (!valid) {
    return GLAY_OK;
  }
  if ((r = glay__gen_take_replaced(&m, true, &rep, error)) != GLAY_OK) {
    return r;
  }
  rep.content_image = c->gen_images;
  if (marker) {
    rep.default_width = rep.default_height = font_size_of(c, c->gen_style);
    rep.object_sized = true;
  }
  if (c->gen_split) {
    return gen_image_item(c, &rep, made, error);
  }
  if ((r = gen_target(c, &parent, error)) != GLAY_OK ||
      (r = image_box(c, parent, c->gen_node, c->gen_pseudo, c->gen_style, c->gen_version, &rep, &b, error)) != GLAY_OK) {
    return r;
  }
  *made = true;
  return GLAY_OK;
}

GLAY_Result glay__gen_counter_images(void * user, GLAY_Box * run, const GMARK_CSS_Counter_Text * text, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Box * parent = glay_box_parent(run), * after = run;
  GLAY_Node node = glay_box_node(run);
  GLAY_Pseudo pseudo = glay_box_pseudo(run);
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(run);
  uint64_t version = glay_box_style_version(run);
  GLAY_Result r = glay__box_set_text(run, text->data ? text->data : "", text->images[0].offset, error);
  for (size_t i = 0; i < text->image_count && r == GLAY_OK; i++) {
    const GMARK_CSS_String * symbol = &text->images[i].symbol->text;
    size_t at = text->images[i].offset, end = i + 1 < text->image_count ? text->images[i + 1].offset : text->length;
    GMARK_CSS_Property_Value parsed;
    GMARK_CSS_Status st;
    GLAY_Replaced m;
    GLAY_BoxReplaced rep;
    GLAY_Box * b = NULL;
    bool valid = true;
    memset(&parsed, 0, sizeof parsed);
    st = gmark_css_parse_property_text(c->registry, "list-style-image", strlen("list-style-image"), symbol->data,
        symbol->length, NULL, &parsed);
    if (st == GMARK_CSS_E_OOM) {
      gmark_css_property_value_free(&parsed);
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory reading an image symbol", NULL);
    }
    if (st != GMARK_CSS_OK || parsed.outcome != GMARK_CSS_PROP_RESULT_VALID || !parsed.set) {
      gmark_css_property_value_free(&parsed);
      return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup serialized an image symbol it does not read back as an image", "content");
    }
    memset(&m, 0, sizeof m);
    m.size = sizeof m;
    r = c->tree->image(c->tree->user, node, pseudo, glay__value_single(gmark_css_value_set_root(parsed.set)), &valid, &m,
        error);
    gmark_css_property_value_free(&parsed);
    if (r == GLAY_OK && valid && (r = glay__gen_take_replaced(&m, true, &rep, error)) == GLAY_OK) {
      rep.default_width = rep.default_height = font_size_of(c, style);
      rep.object_sized = true;
      if ((r = image_box(c, parent, node, pseudo, style, version, &rep, &b, error)) == GLAY_OK) {
        glay__box_move_after(b, after);
        after = b;
      }
    }
    if (r == GLAY_OK && end > at) {
      if ((r = glay__gen_append_sharing(c, parent, node, pseudo, &c->inl.text_mode, style, version, 0, &b, error)) == GLAY_OK &&
          (r = glay__box_set_text(b, text->data + at, end - at, error)) == GLAY_OK) {
        glay__box_move_after(b, after);
        after = b;
      }
    }
  }
  return r;
}

/* A text run of the pseudo-element being generated: its content's text between images. */
static GLAY_Result gen_segment(void * user, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Box * parent = NULL;
  GLAY_Result r = gen_target(c, &parent, error);
  return r != GLAY_OK ? r
                      : glay__gen_append_sharing(c, parent, c->gen_node, c->gen_pseudo, &c->inl.text_mode, c->gen_style, c->gen_version, 0, out,
                            error);
}

/* A leader() of the content of the pseudo-element being generated: a text run of its string, marked as a leader, with
   its line breaks left out ("Line break characters in the leader string must be ignored", CSS Generated Content 3). */
static GLAY_Result gen_leader(void * user, const char * text, size_t length, bool * made, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Box * b = NULL, * parent = NULL;
  char * kept = (char *)c->a->malloc_fn(c->a->ctx, length ? length : 1);
  size_t n = 0;
  GLAY_Result r = GLAY_OK;
  *made = false;
  if (!kept) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a leader's string", NULL);
  }
  for (size_t i = 0; i < length; i++) {
    if (text[i] != '\n' && text[i] != '\r' && text[i] != '\f') {
      kept[n++] = text[i];
    }
  }
  if (n && (r = gen_target(c, &parent, error)) == GLAY_OK &&
      (r = glay__gen_append_sharing(c, parent, c->gen_node, c->gen_pseudo, &c->inl.text_mode, c->gen_style, c->gen_version, 0, &b,
                error)) == GLAY_OK &&
      (r = glay__box_set_text(b, kept, n, error)) == GLAY_OK) {
    glay__box_set_leader(b);
    *made = true;
  }
  c->a->free_fn(c->a->ctx, kept);
  return r;
}

void glay__gen_begin(GLAY_Context * c, GLAY_GenContent * g, GLAY_Box * box, uint64_t version) {
  c->gen_box = box;
  c->gen_images = 0;
  c->gen_flex = c->gen_split = false;
  c->gen_part = GLAY_TABLE_BOX_NONE;
  c->gen_anon = NULL;
  c->gen_frame = SIZE_MAX;
  c->gen_node = g->node;
  c->gen_pseudo = g->pseudo;
  c->gen_style = g->style;
  c->gen_version = version;
  g->image = glay_styled_tree_has(c->tree, GLAY_STYLED_CB_IMAGE) ? gen_image : NULL;
  g->segment = gen_segment;
  g->leader = gen_leader;
}

GLAY_Result glay__gen_first_letter_generated(GLAY_Context * c, GLAY_Box * parent, GLAY_Box * prev, size_t from, const Place * at,
    GLAY_Error * error) {
  bool known = false;
  GLAY_Result r;
  if (!c->fl_style) {
    return GLAY_OK;
  }
  if ((r = glay__counters_settle(c->counters, from, glay__gen_counter_images, c, &known, error)) != GLAY_OK) {
    return r;
  }
  if (!known) {
    return GLAY_OK; /* this generation is not the one laid out */
  }
  for (GLAY_Box * k = prev ? glay_box_next_sibling(prev) : glay_box_first_child(parent); k && c->fl_style;) {
    GLAY_Box * next = glay_box_next_sibling(k);
    if (glay_box_mode(k) != &c->inl.text_mode || glay__box_leader(k)) {
      glay__gen_fl_cancel(c); /* an image or a leader before any letter is in-flow content before it */
    }
    else if ((r = glay__gen_first_letter_run(c, k, at, error)) != GLAY_OK) {
      return r;
    }
    k = next;
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_marker_again(GLAY_Context * c, GLAY_Box * item, GLAY_Box * marker, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay__box_base_style(marker);
  GLAY_GenContent g;
  GLAY_PageUse use;
  bool nonempty = false;
  for (const GLAY_Box * b = marker; b; b = glay__gen_next_in(b, marker)) {
    glay__inline_forget(&c->inl, b);
  }
  for (GLAY_Box * k = (GLAY_Box *)glay__mutable(glay_box_first_child(marker)); k; k = (GLAY_Box *)glay__mutable(glay_box_next_sibling(k))) {
    glay__gen_free_styles(k);
  }
  glay__box_drop_children(marker);
  memset(&g, 0, sizeof g);
  g.node = glay_box_node(marker);
  g.pseudo = glay_box_pseudo(marker);
  g.originating = (const GMARK_CSS_Computed_Style *)glay__box_base_style(item);
  g.refuse = glay__gen_content_refuse;
  g.user = c;
  g.style = style;
  g.box = marker;
  g.applies = false;
  glay__gen_begin(c, &g, marker, glay_box_style_version(marker));
  c->marker_custom = !glay__is_keyword(gmark_css_computed_root(style, c->props.content), "normal");
  memset(&use, 0, sizeof use);
  use.c = c;
  use.node = g.node;
  use.pseudo = g.pseudo;
  use.place.box = marker;
  use.place.at = glay__counters_now(c->counters) + 1;
  use.place.around = glay_box_parent(item);
  g.named = glay__page_use;
  g.named_user = &use;
  GLAY_Result r = glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
  glay__box_cache_drop_up(marker);
  glay__box_renew_up(marker);
  return r;
}

GLAY_Result glay__gen_marker(GLAY_Context * c, size_t fi, GLAY_Box * item, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * originating,
    GLAY_Error * error) {
  const Frame * f = &c->frames[fi];
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  const GMARK_CSS_Value * position;
  GLAY_Box * b = NULL, * parent = NULL;
  GLAY_GenContent g;
  GLAY_PageUse use;
  bool nonempty = false, item_inline, ok = false;
  Made made;
  GLAY_Result r = glay__gen_style(c, f->node, pseudo, &style, &version, error);
  if (r == GLAY_OK && !style && pseudo != GLAY_PSEUDO_MARKER) {
    /* A list item ::before, ::after or ::details-content always originates a marker (CSS Lists 3, 3.1): a tree that
       says it has none is wrong about its own pseudo-elements, as one that gives an element no style is. */
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The tree gave a list item ::before, ::after or ::details-content no ::marker style",
        "style");
  }
  if (r != GLAY_OK || !style) {
    return r;
  }
  if (pseudo == GLAY_PSEUDO_FOOTNOTE_MARKER) {
    /* "This pseudo-element behaves like a ::marker pseudo-element", but that "the default style should include list-style-position: inside", which is its own
       and not its element's; and no list style gives it a content. */
    originating = style;
    if (glay__is_keyword(gmark_css_computed_root(style, c->props.content), "normal")) {
      gmark_css_computed_free(style);
      return GLAY_OK;
    }
  }
  if (!glay__marker_generates(&c->props, style, originating)) {
    gmark_css_computed_free(style);
    return GLAY_OK;
  }
  position = gmark_css_computed_root(originating, c->props.list_style_position);
  if (!position) {
    gmark_css_computed_free(style);
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup has no computed list-style-position", "list-style-position");
  }
  if ((uint64_t)fi + 3 > c->limits.max_depth) {
    gmark_css_computed_free(style);
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  item_inline = item ? glay__inline_level(&c->inl, item) && !glay__inline_atomic(&c->inl, item) : f->kind == FRAME_INLINE;
  memset(&made, 0, sizeof made);
  made.makes_box = true;
  made.style = style;
  made.version = version;
  if (!item_inline && !glay__is_keyword(position, "inside")) {
    GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    if (!item && !f->mixed) {
      /* The list item's own inline formatting context holds the marker's line box contribution. */
      if ((r = glay__gen_ensure_ifc(c, fi, &ok, error)) != GLAY_OK || !ok) {
        gmark_css_computed_free(style);
        return r;
      }
    }
    /* Its own inline formatting context: its text. */
    if ((r = glay__gen_container_check(c, f->node, pseudo, style, &own, &ok, error)) != GLAY_OK || !ok) {
      gmark_css_computed_free(style);
      return r;
    }
    made.mode = &c->marker_mode;
    /* (It is in a multi-column container's own box, before the one that its columns are of.) */
    parent = item ? item : glay__multicol_around(f->box);
  }
  else {
    InlineRefusal ir;
    ir.c = c;
    ir.node = f->node;
    ir.pseudo = pseudo;
    /* An inline ::before or ::after is in its element's block container's inline formatting context, already asked for;
       a block-level or atomic one's is its own. */
    if (!item && ((r = glay__gen_ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok)) {
      gmark_css_computed_free(style);
      return r;
    }
    if ((r = glay__inline_check_style(&c->inl, style, glay__gen_inline_refuse, &ir, &ok, error)) != GLAY_OK || !ok ||
        (r = glay__gen_ledger(c, f->node, pseudo, style, LEDGER_INLINE, error)) != GLAY_OK) {
      gmark_css_computed_free(style);
      return r;
    }
    if (item) {
      parent = glay__multicol_flow(item) ? (GLAY_Box *)glay__mutable(glay__multicol_flow(item)) : item;
    }
    else if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK) {
      gmark_css_computed_free(style);
      return r;
    }
    made.mode = &c->inl.inline_mode;
  }
  if ((r = glay__gen_append(c, parent, f->node, pseudo, &made, &b, error)) != GLAY_OK) {
    return r;
  }
  if (made.mode == &c->marker_mode && glay__multicol_flow(parent)) {
    glay__box_move_to_end((GLAY_Box *)glay__mutable(glay__multicol_flow(parent)));
  }
  memset(&g, 0, sizeof g);
  g.node = f->node;
  g.pseudo = pseudo;
  g.originating = originating;
  g.refuse = glay__gen_content_refuse;
  g.user = c;
  g.style = style;
  g.box = b;
  g.applies = false;
  glay__gen_begin(c, &g, b, version);
  c->marker_custom = !glay__is_keyword(gmark_css_computed_root(style, c->props.content), "normal");
  memset(&use, 0, sizeof use);
  use.c = c;
  use.node = g.node;
  use.pseudo = pseudo;
  use.place.box = b;
  use.place.at = glay__counters_now(c->counters) + 1;
  use.place.around = c->frames[f->block].box;
  g.named = glay__page_use;
  g.named_user = &use;
  return glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
}
