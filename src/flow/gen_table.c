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
 * Box generation for tables: the ten `display` values of a table and its parts, and the anonymous boxes that make a
 * whole table of them (CSS Tables 3, "Fixup"; CSS 2, 17.2.1).
 *
 * The text changes a finished tree in three passes. Box generation meets the children once and in order, and each
 * child settles by itself which anonymous boxes are open around it (glay__gen_table_item()):
 *
 * - in a part of a table, what may not be its child goes into an anonymous cell, in an anonymous row where the part is no
 *   row. The run ends at the next child that may, or at a cell;
 * - elsewhere, a part goes into an anonymous table, with a cell in an anonymous row of it. Anything else ends it;
 * - white space next to a part waits for what comes after it (glay__gen_table_text()).
 *
 * `display: contents` elements are looked through: the state is kept in the frame under them (Frame::base).
 *
 * An anonymous box has the style of the element it is made for, as every anonymous box here: a reader of its box asks
 * glay_box_anonymous() and takes the initial value of what is not inherited.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "gen_internal.h"

#include <stdint.h>
#include <string.h>

bool glay__gen_table_proper(GLAY_TableBoxPart parent, GLAY_TableBoxPart part) {
  switch (parent) {
  case GLAY_TABLE_BOX_GRID:
    return part >= GLAY_TABLE_BOX_ROW_GROUP && part != GLAY_TABLE_BOX_CELL;
  case GLAY_TABLE_BOX_ROW_GROUP:
  case GLAY_TABLE_BOX_HEADER_GROUP:
  case GLAY_TABLE_BOX_FOOTER_GROUP:
    return part == GLAY_TABLE_BOX_ROW;
  case GLAY_TABLE_BOX_ROW:
    return part == GLAY_TABLE_BOX_CELL;
  case GLAY_TABLE_BOX_COLUMN_GROUP:
    return part == GLAY_TABLE_BOX_COLUMN;
  default:
    return false;
  }
}

const GLAY_Mode * glay__gen_table_mode(const GLAY_Context * c, GLAY_TableBoxPart part) {
  switch (part) {
  case GLAY_TABLE_BOX_WRAPPER: return &c->table.wrapper;
  case GLAY_TABLE_BOX_GRID: return &c->table.grid;
  case GLAY_TABLE_BOX_CELL: return &c->table.cell;
  case GLAY_TABLE_BOX_CAPTION: return &c->table.caption;
  default: return &c->table.part;
  }
}

static GLAY_TableBoxPart part_of(GLAY_TableRole role) {
  switch (role) {
  case GLAY_TABLE_ROLE_TABLE:
  case GLAY_TABLE_ROLE_INLINE_TABLE: return GLAY_TABLE_BOX_WRAPPER;
  case GLAY_TABLE_ROLE_ROW_GROUP: return GLAY_TABLE_BOX_ROW_GROUP;
  case GLAY_TABLE_ROLE_HEADER_GROUP: return GLAY_TABLE_BOX_HEADER_GROUP;
  case GLAY_TABLE_ROLE_FOOTER_GROUP: return GLAY_TABLE_BOX_FOOTER_GROUP;
  case GLAY_TABLE_ROLE_ROW: return GLAY_TABLE_BOX_ROW;
  case GLAY_TABLE_ROLE_CELL: return GLAY_TABLE_BOX_CELL;
  case GLAY_TABLE_ROLE_COLUMN_GROUP: return GLAY_TABLE_BOX_COLUMN_GROUP;
  case GLAY_TABLE_ROLE_COLUMN: return GLAY_TABLE_BOX_COLUMN;
  case GLAY_TABLE_ROLE_CAPTION: return GLAY_TABLE_BOX_CAPTION;
  default: return GLAY_TABLE_BOX_NONE;
  }
}

bool glay__gen_table_part(GLAY_TableRole role) {
  return part_of(role) > GLAY_TABLE_BOX_WRAPPER;
}

GLAY_Result glay__gen_table(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, bool replaced,
    const Place * place, GLAY_DisplayRead * display, Made * out) {
  const bool element = pseudo == GLAY_PSEUDO_NONE;
  GLAY_TableRole role = display->table;
  if (replaced) {
    /* "If the computed value of the 'display' property" of a replaced element is a table's, it is a block or an inline one
       by its outer display type; a part's "must be treated as" `inline` (CSS Tables 3, "Table structure"). */
    display->kind = role == GLAY_TABLE_ROLE_TABLE ? GLAY_DISPLAY_BLOCK : GLAY_DISPLAY_INLINE;
    return GLAY_OK;
  }
  if (element && (glay__gen_html_named(c, n, "br") || glay__gen_html_named(c, n, "wbr"))) {
    display->kind = GLAY_DISPLAY_INLINE; /* a break whatever its display, but for `block` (element_in()) */
    return GLAY_OK;
  }
  const bool control = element && glay__gen_control(c, n, out->html.input);
  const bool checkable = element && glay__gen_html_named(c, n, "input") && out->html.input == GLAY_HTML_INPUT_CHECKABLE;
  const bool native = (checkable || (control && glay__gen_html_named(c, n, "button"))) && !glay__appearance_devolves(&c->props, style);
  if (control || (checkable && native)) {
    /* The inner display type of these "is always 'flow-root'" (HTML, "Form controls"), and a button is an inline-block if
       its outer one is inline, else `flow-root` ("Button layout"). A part has no outer display type. With its native
       appearance a button is a replaced element (CSS UI 4, 7.1), whose part is inline as above; the others with theirs
       were answered there. A checkbox or radio button without its own is a table or its part all the same, as any element
       is, in both browsers and against HTML. The rule leaves out an image button. */
    display->kind = role == GLAY_TABLE_ROLE_INLINE_TABLE || (native && role != GLAY_TABLE_ROLE_TABLE) ? GLAY_DISPLAY_INLINE_BLOCK
                                                                                                    : GLAY_DISPLAY_FLOW_ROOT;
    return GLAY_OK;
  }
  if (out->legend || (!element && place && place->item && !place->legacy)) {
    /* Blockified (CSS Display 3, 2.7), where markup does not know that it is: a rendered legend, and a pseudo-element
       that is a flex or grid item. */
    if (role != GLAY_TABLE_ROLE_TABLE && role != GLAY_TABLE_ROLE_INLINE_TABLE) {
      display->kind = GLAY_DISPLAY_FLOW_ROOT;
      return GLAY_OK;
    }
    role = GLAY_TABLE_ROLE_TABLE;
  }
  out->part = part_of(role);
  display->kind = role == GLAY_TABLE_ROLE_INLINE_TABLE ? GLAY_DISPLAY_INLINE_BLOCK : GLAY_DISPLAY_FLOW_ROOT;
  return GLAY_OK;
}

/* ---- anonymous boxes ---- */

static GLAY_BoxTable record(GLAY_TableBoxPart part) {
  const uint32_t spans = part == GLAY_TABLE_BOX_CELL || part == GLAY_TABLE_BOX_COLUMN || part == GLAY_TABLE_BOX_COLUMN_GROUP;
  GLAY_BoxTable t;
  t.part = part;
  t.columns = spans;
  t.rows = part == GLAY_TABLE_BOX_CELL;
  return t;
}

static GLAY_Result anonymous(GLAY_Context * c, GLAY_Box * parent, GLAY_TableBoxPart part, const GLAY_Mode * mode,
    const GMARK_CSS_Computed_Style * style, uint64_t version, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Result r = glay__gen_append_sharing(c, parent, NULL, GLAY_PSEUDO_NONE, mode, style, version, 0, out, error);
  if (r == GLAY_OK) {
    glay__box_set_table(*out, record(part));
    r = glay__gen_table_snap(c, glay_box_node(parent), glay_box_pseudo(parent), part, style, error);
  }
  return r;
}

GLAY_Result glay__gen_table_snap(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, GLAY_TableBoxPart part,
    const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  return part >= GLAY_TABLE_BOX_ROW_GROUP && part != GLAY_TABLE_BOX_CELL && glay__box_snaps(&c->props, style)
      ? glay__gen_refuse(c, node, pseudo, "box-snap on a part of a table", "7.Z9", error)
      : GLAY_OK;
}

/* An anonymous box of `part` in `parent`, a part of a table, whose style is its own. */
static GLAY_Result anonymous_in(GLAY_Context * c, GLAY_Box * parent, GLAY_TableBoxPart part, GLAY_Box ** out, GLAY_Error * error) {
  return anonymous(c, parent, part, part == GLAY_TABLE_BOX_CELL ? &c->table.anonymous_cell : &c->table.part,
      (const GMARK_CSS_Computed_Style *)glay_box_style(parent), glay_box_style_version(parent), out, error);
}

/* Open the anonymous table of the parts among the children of frame `b`, a block's or an inline box's: an inline-table in
   an inline box, else a table. It has no line of the block it is in, whose first letter is not in it. */
static GLAY_Result open_table(GLAY_Context * c, size_t b, GLAY_Error * error) {
  Frame * f = &c->frames[b];
  const bool in_line = f->kind == FRAME_INLINE;
  GLAY_Box * parent = NULL, * wrapper = NULL;
  uint64_t version = glay_box_style_version(f->box);
  GLAY_Result r;
  if (c->fl_style && (in_line || c->fl_frame == f->block)) {
    glay__gen_fl_cancel(c);
  }
  if (in_line) {
    if ((r = glay__gen_inline_target(c, b, &parent, error)) != GLAY_OK) {
      return r;
    }
  }
  else if ((r = glay__gen_block_target(c, b, &parent, error)) != GLAY_OK) {
    return r;
  }
  f->grid_groups = 0;
  f->grid_row = NULL;
  if ((r = anonymous(c, parent, GLAY_TABLE_BOX_WRAPPER, in_line ? &c->inl.atomic_table_mode : &c->table.wrapper, f->style, version,
           &wrapper, error)) != GLAY_OK) {
    return r;
  }
  return anonymous(c, wrapper, GLAY_TABLE_BOX_GRID, &c->table.grid, f->style, version, &f->grid, error);
}

/* ---- white space ---- */

void glay__gen_table_clear(GLAY_Context * c) {
  while (c->space_count) {
    gmark_css_computed_free(c->spaces[--c->space_count].style);
  }
}

static GLAY_Result space_keep(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  if (c->space_count == c->space_cap) {
    size_t cap = c->space_cap ? c->space_cap * 2 : 8;
    TextSpace * grown = cap > SIZE_MAX / sizeof *grown ? NULL
                                                        : (TextSpace *)c->a->realloc_fn(c->a->ctx, c->spaces, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping white space between the parts of a table", NULL);
    }
    c->spaces = grown;
    c->space_cap = cap;
  }
  c->spaces[c->space_count].node = n;
  c->spaces[c->space_count].style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  c->space_count++;
  return GLAY_OK;
}

/* Give the white space that waits to frame `b`, whose children it is among. */
static GLAY_Result spaces_give(GLAY_Context * c, size_t b, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  c->spaces_out = true;
  for (size_t i = 0; i < c->space_count && r == GLAY_OK; i++) {
    r = glay__gen_text_styled(c, b, c->spaces[i].node, c->spaces[i].style, error);
  }
  c->spaces_out = false;
  glay__gen_table_clear(c);
  return r;
}

static bool white(const char * s, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r' && s[i] != '\f') {
      return false;
    }
  }
  return true;
}

/* ---- children ---- */

bool glay__gen_table_columns_only(const GLAY_Context * c, size_t fi) {
  const size_t b = c->frames[fi].base;
  return c->frames[b].slot && c->frames[b - 1].part == GLAY_TABLE_BOX_COLUMN_GROUP;
}

/* The box of the part whose slot frame `b` is. */
static GLAY_Box * slot_of(const GLAY_Context * c, size_t b) {
  return c->frames[b - 1].box;
}

static void cell_close(GLAY_Context * c, size_t b) {
  Frame * f = &c->frames[b];
  f->cell = false;
  f->box = slot_of(c, b);
  f->anon = NULL;
  f->any_inline = f->mixed = false;
  f->grid = f->grid_row = NULL;
}

/* Something that is no part of the table is about to go into slot `b`: into the anonymous cell open there, or a new one,
   whose run of children begins at `stage` and `n` (glay__gen_run_mixed()) of frame `fi`. `block`: a block-level box. */
static GLAY_Result cell_open(GLAY_Context * c, size_t b, size_t fi, int stage, GLAY_Node n, GLAY_Pseudo pseudo, bool block,
    GLAY_Error * error) {
  Frame * f = &c->frames[b];
  GLAY_Box * in = slot_of(c, b), * cell = NULL;
  bool mixed = block;
  GLAY_Result r;
  if (f->cell) {
    return GLAY_OK;
  }
  if (!mixed && (r = glay__gen_run_mixed(c, fi, stage, n, pseudo, c->frames[b - 1].part, &mixed, error)) != GLAY_OK) {
    return r;
  }
  if (c->frames[b - 1].part != GLAY_TABLE_BOX_ROW) {
    if (!f->row && (r = anonymous_in(c, in, GLAY_TABLE_BOX_ROW, &f->row, error)) != GLAY_OK) {
      return r;
    }
    in = f->row;
  }
  if ((r = anonymous_in(c, in, GLAY_TABLE_BOX_CELL, &cell, error)) != GLAY_OK) {
    return r;
  }
  f->cell = true;
  f->box = cell;
  f->mixed = mixed;
  return GLAY_OK;
}

/* A child of frame `b` that is no part of a table: it ends an anonymous table before it, goes into an anonymous cell where
   the frame is a part's, and the white space before it is kept, as it is not between two parts. */
static GLAY_Result other(GLAY_Context * c, size_t b, size_t fi, int stage, GLAY_Node n, GLAY_Pseudo pseudo, bool block,
    GLAY_Error * error) {
  GLAY_Result r;
  c->frames[b].grid = c->frames[b].grid_row = NULL;
  if ((c->frames[b].slot && (r = cell_open(c, b, fi, stage, n, pseudo, block, error)) != GLAY_OK) ||
      (r = spaces_give(c, b, error)) != GLAY_OK) {
    return r;
  }
  c->frames[b].item = true;
  c->frames[b].after_part = false;
  return GLAY_OK;
}

/* Where the scan of what follows pseudo-element `pseudo` or element `n` begins, itself first. A box of the scroll container
   at its start (its marker group, a button) is not scanned itself, but it is before everything else. */
static int stage_of(GLAY_Pseudo pseudo) {
  switch (pseudo) {
  case GLAY_PSEUDO_NONE:
  case GLAY_PSEUDO_DETAILS_CONTENT:
  case GLAY_PSEUDO_DEFAULT_SUMMARY: return SCAN_KIDS;
  case GLAY_PSEUDO_AFTER:
  case GLAY_PSEUDO_DETAILS_CONTENT_AFTER: return SCAN_AFTER;
  default: return SCAN_BEFORE;
  }
}

/* The first header group of a table is its header, and the first footer group its footer: "any other such element must be
   treated as if it had 'display: table-row-group'" (CSS 2, 17.2). */
static GLAY_TableBoxPart group_of(GLAY_TableBoxPart part, unsigned * seen) {
  const unsigned bit = part == GLAY_TABLE_BOX_HEADER_GROUP ? 1 : part == GLAY_TABLE_BOX_FOOTER_GROUP ? 2 : 0;
  if (bit && (*seen & bit)) {
    return GLAY_TABLE_BOX_ROW_GROUP;
  }
  *seen |= bit;
  return part;
}

GLAY_Result glay__gen_table_item(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Pseudo pseudo, Made * made, GLAY_Box ** parent,
    GLAY_Error * error) {
  const size_t b = c->frames[fi].base;
  Frame * f = &c->frames[b];
  GLAY_Result r;
  *parent = NULL;
  if (!made->makes_box || made->top) {
    return GLAY_OK; /* a box of the top layer is no child of its element's parent's */
  }
  if (made->part == GLAY_TABLE_BOX_NONE || made->part == GLAY_TABLE_BOX_WRAPPER) {
    return f->slot || f->grid || f->after_part
        ? other(c, b, fi, stage_of(pseudo), n, pseudo, !made->inline_level && !made->oof, error)
        : GLAY_OK;
  }
  glay__gen_leads_drop(c); /* in a legacy box, a part after a part makes no other call that ends a text sequence */
  if (f->slot) {
    const GLAY_TableBoxPart in = c->frames[b - 1].part;
    if (made->part == GLAY_TABLE_BOX_CELL || glay__gen_table_proper(in, made->part)) {
      glay__gen_table_clear(c); /* between two parts, or at the start */
      cell_close(c, b);
      f->item = f->after_part = true;
      if (!glay__gen_table_proper(in, made->part)) {
        /* A cell in a table or a row group. */
        if (!f->row && (r = anonymous_in(c, slot_of(c, b), GLAY_TABLE_BOX_ROW, &f->row, error)) != GLAY_OK) {
          return r;
        }
        *parent = f->row;
        return GLAY_OK;
      }
      f->row = NULL;
      made->part = group_of(made->part, &c->frames[b - 1].groups);
      *parent = made->part == GLAY_TABLE_BOX_CAPTION ? glay_box_parent(slot_of(c, b)) : slot_of(c, b);
      return GLAY_OK;
    }
    if ((r = cell_open(c, b, fi, stage_of(pseudo), n, pseudo, true, error)) != GLAY_OK) {
      return r;
    }
  }
  glay__gen_table_clear(c); /* it waits after a part, or at the start of a part: this is one too */
  f->item = f->after_part = true;
  if (!f->grid && (r = open_table(c, b, error)) != GLAY_OK) {
    return r;
  }
  if (made->part == GLAY_TABLE_BOX_CELL) {
    if (!f->grid_row && (r = anonymous_in(c, f->grid, GLAY_TABLE_BOX_ROW, &f->grid_row, error)) != GLAY_OK) {
      return r;
    }
    *parent = f->grid_row;
    return GLAY_OK;
  }
  f->grid_row = NULL;
  made->part = group_of(made->part, &f->grid_groups);
  *parent = made->part == GLAY_TABLE_BOX_CAPTION ? glay_box_parent(f->grid) : f->grid;
  return GLAY_OK;
}

GLAY_Result glay__gen_table_text(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, bool * taken, GLAY_Error * error) {
  const size_t b = c->frames[fi].base;
  const Frame * f = &c->frames[b];
  *taken = false;
  if (c->spaces_out || (!f->slot && !f->after_part)) {
    return GLAY_OK;
  }
  if (!len || glay__gen_table_columns_only(c, fi)) {
    *taken = true;
    return GLAY_OK;
  }
  if ((f->after_part || !f->item) && c->tree->kind(c->tree->user, n) == GLAY_NODE_TEXT && white(s, len)) {
    /* "Anonymous inline boxes which contain only white space" make no box between two parts of a table, nor at the start or
       the end of one: whether this is one, the box after it says. */
    *taken = true;
    return space_keep(c, n, style, error);
  }
  return other(c, b, fi, SCAN_KIDS, n, GLAY_PSEUDO_NONE, false, error);
}

GLAY_Result glay__gen_table_content(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Pseudo pseudo, GLAY_Error * error) {
  return other(c, c->frames[fi].base, fi, stage_of(pseudo), n, pseudo, false, error);
}

GLAY_Result glay__gen_table_end(GLAY_Context * c, size_t fi, GLAY_Error * error) {
  Frame * f = &c->frames[fi];
  GLAY_Result r = GLAY_OK;
  if (f->kind == FRAME_CONTENTS || !c->space_count) {
    return GLAY_OK;
  }
  if (f->slot) {
    glay__gen_table_clear(c);
    return GLAY_OK;
  }
  f->grid = f->grid_row = NULL;
  r = spaces_give(c, fi, error);
  c->frames[fi].after_part = false;
  return r;
}

/* ---- boxes ---- */

/* The spans of element `n`, which is `part`. They are attributes of HTML's (and MathML's) own elements, and count where the
   element's box is what the element is: `colspan` and `rowspan` on a cell, `span` on a column or a column group, either of
   them for either element. */
static GLAY_Result spans(GLAY_Context * c, GLAY_Node n, GLAY_BoxTable * t, GLAY_Error * error) {
  const bool column = glay__gen_html_named(c, n, "col") || glay__gen_html_named(c, n, "colgroup");
  uint32_t columns = 1, rows = 1;
  GLAY_Result r;
  if (!t->columns || column != (t->part != GLAY_TABLE_BOX_CELL) || !glay_styled_tree_has(c->tree, GLAY_STYLED_CB_CELL_SPANS)) {
    return GLAY_OK;
  }
  if ((r = c->tree->cell_spans(c->tree->user, n, &columns, &rows, error)) != GLAY_OK) {
    return r;
  }
  t->columns = columns ? columns : 1;
  t->rows = column ? 0 : rows;
  return GLAY_OK;
}

GLAY_Result glay__gen_table_box(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const Made * made, GLAY_Box * b,
    GLAY_Box ** in, GLAY_Error * error) {
  GLAY_BoxTable t = record(made->part);
  GLAY_Result r;
  if (pseudo == GLAY_PSEUDO_NONE && (r = spans(c, n, &t, error)) != GLAY_OK) {
    return r;
  }
  glay__box_set_table(b, t);
  *in = b;
  if (made->part == GLAY_TABLE_BOX_WRAPPER) {
    if ((r = glay__gen_append_sharing(c, b, n, pseudo, &c->table.grid, (const GMARK_CSS_Computed_Style *)glay_box_style(b),
             made->version, 0, in, error)) != GLAY_OK) {
      return r;
    }
    glay__box_set_table(*in, record(GLAY_TABLE_BOX_GRID));
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_table_slot(GLAY_Context * c, size_t count, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  Frame s;
  memset(&s, 0, sizeof s);
  s.node = f->node;
  s.pseudo = f->pseudo;
  s.details = f->details;
  s.summary = f->summary;
  s.kind = FRAME_BLOCK;
  s.box = f->box;
  s.style = f->style;
  s.block = count;
  s.align = f->align;
  s.style_contain = f->style_contain;
  s.slot = true;
  return glay__gen_push(c, count, &s, error);
}

GLAY_Result glay__gen_table_gen_cell(GLAY_Context * c, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Box * in = c->gen_box;
  GLAY_Result r;
  if (c->gen_part != GLAY_TABLE_BOX_ROW && (r = anonymous_in(c, in, GLAY_TABLE_BOX_ROW, &in, error)) != GLAY_OK) {
    return r;
  }
  return anonymous_in(c, in, GLAY_TABLE_BOX_CELL, out, error);
}

/* ---- the boxes of a table, for its layout ---- */

static bool is_part(const GLAY_Box * b, GLAY_TableBoxPart part) {
  return glay__box_table(b)->part == part;
}

static bool is_group(const GLAY_Box * b) {
  return is_part(b, GLAY_TABLE_BOX_ROW_GROUP) || is_part(b, GLAY_TABLE_BOX_HEADER_GROUP) || is_part(b, GLAY_TABLE_BOX_FOOTER_GROUP);
}

/* Write down (or with NULL lists count) row `row` and its cells. */
static void take_row(GLAY_TableBoxes * t, const GLAY_Box * row, bool write) {
  for (const GLAY_Box * k = glay_box_first_child(row); k; k = glay_box_next_sibling(k)) {
    if (write) {
      t->cells[t->cell_count] = k;
    }
    t->cell_count++;
  }
  if (write) {
    t->rows[t->row_count] = row;
    t->group_of_row[t->row_count] = (uint32_t)(t->group_count - 1);
  }
  t->row_count++;
}

/* A group begins: `box`, or NULL for the rows that are the table's own children. */
static void take_group(GLAY_TableBoxes * t, const GLAY_Box * box, bool write) {
  if (write) {
    t->groups[t->group_count] = box;
  }
  t->group_count++;
}

/* One pass over the grid's children: the header, everything in order, the footer. The second pass writes what the first
   counted. */
static void take(GLAY_TableBoxes * t, const GLAY_Box * grid, bool write) {
  t->column_count = t->group_count = t->row_count = t->cell_count = 0;
  for (int at = 0; at < 3; at++) {
    bool loose = false; /* the rows before are the table's own children, in one group */
    for (const GLAY_Box * k = glay_box_first_child(grid); k; k = glay_box_next_sibling(k)) {
      const int place = is_part(k, GLAY_TABLE_BOX_HEADER_GROUP) ? 0 : is_part(k, GLAY_TABLE_BOX_FOOTER_GROUP) ? 2 : 1;
      if (at == 1 && (is_part(k, GLAY_TABLE_BOX_COLUMN) || is_part(k, GLAY_TABLE_BOX_COLUMN_GROUP))) {
        const GLAY_Box * col = is_part(k, GLAY_TABLE_BOX_COLUMN) ? k : glay_box_first_child(k);
        for (col = col ? col : k; col; col = col == k ? NULL : glay_box_next_sibling(col)) {
          if (write) {
            t->columns[t->column_count] = col;
          }
          t->column_count++;
        }
        continue;
      }
      if (place != at) {
        continue;
      }
      if (is_group(k)) {
        loose = false;
        take_group(t, k, write);
        for (const GLAY_Box * row = glay_box_first_child(k); row; row = glay_box_next_sibling(row)) {
          take_row(t, row, write);
        }
      }
      else {
        if (!loose) {
          take_group(t, NULL, write);
        }
        loose = true;
        take_row(t, k, write);
      }
    }
  }
}

GLAY_Result glay__table_boxes(const GLAY_Allocator * a, const GLAY_Box * grid, uint64_t max_cells, GLAY_TableBoxes * out,
    GLAY_Error * error) {
  GLAY_TableBoxes t;
  size_t boxes;
  const GLAY_Box ** list;
  memset(&t, 0, sizeof t);
  take(&t, grid, false);
  if ((uint64_t)t.cell_count > max_cells || (uint64_t)t.column_count > max_cells || (uint64_t)t.row_count > max_cells) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "A table has more cells, rows or columns than the limit allows", "max_table_cells");
  }
  boxes = t.column_count + t.group_count + t.row_count + t.cell_count;
  list = (const GLAY_Box **)a->malloc_fn(a->ctx, (boxes + 1) * sizeof *list);
  t.group_of_row = (uint32_t *)a->malloc_fn(a->ctx, (t.row_count + 1) * sizeof *t.group_of_row);
  t.sized = (bool *)a->calloc_fn(a->ctx, t.column_count + 1, sizeof *t.sized);
  if (!list || !t.group_of_row || !t.sized) {
    a->free_fn(a->ctx, (void *)list);
    a->free_fn(a->ctx, t.group_of_row);
    a->free_fn(a->ctx, t.sized);
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory listing the boxes of a table", NULL);
  }
  t.columns = list;
  t.groups = t.columns + t.column_count;
  t.rows = t.groups + t.group_count;
  t.cells = t.rows + t.row_count;
  take(&t, grid, true);
  *out = t;
  return GLAY_OK;
}

GLAY_Result glay__table_boxes_grid(const GLAY_Allocator * a, const GLAY_TableBoxes * t, bool fixed, uint64_t max_cells,
    uint64_t max_span, GLAY_TableGrid * out, GLAY_Error * error) {
  GLAY_TableGridInput in;
  GLAY_TableColumn * columns = (GLAY_TableColumn *)a->malloc_fn(a->ctx, (t->column_count + 1) * sizeof *columns);
  GLAY_TableRow * rows = (GLAY_TableRow *)a->calloc_fn(a->ctx, t->row_count + 1, sizeof *rows);
  GLAY_TableSpan * cells = (GLAY_TableSpan *)a->malloc_fn(a->ctx, (t->cell_count + 1) * sizeof *cells);
  GLAY_Result r;
  if (!columns || !rows || !cells) {
    r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory working out the slots of a table", NULL);
    goto done;
  }
  for (size_t i = 0; i < t->column_count; i++) {
    columns[i].span = glay__box_table(t->columns[i])->columns;
    columns[i].sized = t->sized[i];
  }
  for (size_t i = 0, cell = 0; i < t->row_count; i++) {
    rows[i].group = t->group_of_row[i];
    for (; cell < t->cell_count && glay_box_parent(t->cells[cell]) == t->rows[i]; cell++) {
      cells[cell].columns = glay__box_table(t->cells[cell])->columns;
      cells[cell].rows = glay__box_table(t->cells[cell])->rows;
      rows[i].cells++;
    }
  }
  memset(&in, 0, sizeof in);
  in.columns = columns;
  in.column_count = t->column_count;
  in.rows = rows;
  in.row_count = t->row_count;
  in.cells = cells;
  in.cell_count = t->cell_count;
  in.fixed = fixed;
  in.max_cells = max_cells;
  in.max_span = max_span;
  r = glay__table_grid(a, &in, out, NULL, error);
done:
  a->free_fn(a->ctx, columns);
  a->free_fn(a->ctx, rows);
  a->free_fn(a->ctx, cells);
  return r;
}

void glay__table_boxes_free(const GLAY_Allocator * a, GLAY_TableBoxes * t) {
  a->free_fn(a->ctx, (void *)t->columns);
  a->free_fn(a->ctx, t->group_of_row);
  a->free_fn(a->ctx, t->sized);
  memset(t, 0, sizeof *t);
}

bool glay__table_cell_empty(const GLAY_Box * cell) {
  size_t n = 0;
  if (glay_box_text(cell, &n) && n) {
    return false;
  }
  for (const GLAY_Box * k = glay_box_first_child(cell); k; k = glay_box_next_sibling(k)) {
    if (!glay__box_abspos(k)) {
      return false;
    }
  }
  return true;
}
