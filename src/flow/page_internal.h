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
 * Pages (page.c; design.md section 18): the mode of a page box, which holds the page area, a fragment of the document, and
 * the margin boxes around it.
 */

#ifndef GHOTI_IO_GLAY_PAGE_INTERNAL_H
#define GHOTI_IO_GLAY_PAGE_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The mode of a page box. A layout context holds one of these. */
typedef struct GLAY_PageModes {
  GLAY_BlockModeData data;
  GLAY_Mode page;
} GLAY_PageModes;

/** The margin boxes there may be, in the order of their pseudo-elements: clockwise from the top left corner. */
#define GLAY_PAGE_MARGIN_BOXES 16

/** Some counters by name with a value each, the outermost first where a name is there more than once. The names are the list's own. */
typedef struct GLAY_PageCounter {
  char * name;
  size_t length;
  int64_t value;
} GLAY_PageCounter;
typedef struct GLAY_PageCounters {
  GLAY_PageCounter * items;
  size_t count, cap;
} GLAY_PageCounters;

/** The boxes of the footnotes that are called on one page, and those of them that are left for the next one (page_notes.c). */
typedef struct GLAY_NoteGroup GLAY_NoteGroup;
typedef struct GLAY_NoteRest GLAY_NoteRest;

/** A page float that a page leaves to a later one (page_float.c). */
typedef struct GLAY_FloatLeft {
  size_t name;   /**< In the context's `page_names`. */
  uint32_t from; /**< The first page it can be on: */
  bool deferred; /**< by `float-defer`, which a document that ends sooner does not wait for. */
} GLAY_FloatLeft;

/** A page float of a column that `float-defer` puts off past the columns of a page: which, and how many columns after its anchor's there are up to the
    end of the page. */
typedef struct GLAY_ColumnPast {
  size_t name;
  uint64_t columns;
} GLAY_ColumnPast;

/** What a layout context keeps of a page beside its box. */
typedef struct GLAY_PageRecord {
  GLAY_PageCounters after;                       /**< The counters of page contexts as the page leaves them to the next. */
  GLAY_BoxTree * boxes[GLAY_PAGE_MARGIN_BOXES];  /**< A tree for each margin box of the page last laid out, NULL for none. */
  uint64_t sum;                                  /**< Of what is in them. */
  double extent, moved;                          /**< The extent of the document's part of its page area along the pages, px, and GLAY_PageReach::moved. */
  GLAY_BoxTree * notes;                          /**< The footnote area's box, NULL for none; */
  GLAY_NoteGroup ** groups;                      /**< whose footnotes are in it (page_notes.c); */
  size_t group_count;
  GLAY_NoteRest * rest;                          /**< and what of them goes on at the next page. */
  size_t rest_count;
  bool ended;                                    /**< The document is at its end there, and only what is left of footnotes or was moved is on the pages after. */
  bool resets_notes;                             /**< Its page context sets the `footnote` counter, to this: */
  int64_t notes_from;
  GLAY_BoxTree ** floats;                        /**< A tree for each page float on it, */
  size_t float_count;
  GLAY_FloatLeft * floats_left;                  /**< and those it leaves to later pages, in document order. */
  size_t floats_left_count;
  GLAY_ColumnPast * column_past;                 /**< And the page floats of columns that are still put off, in document order. */
  size_t column_past_count;
} GLAY_PageRecord;

/** A `width`, `min-width` or `max-width` of a footnote area that is as wide as its content: what it is, and the length there is of it. */
typedef struct GLAY_NotesSize {
  GLAY_SizeValueKind kind; /**< GLAY_SV_AUTO too where nothing is given; */
  GLAY_Unit length;        /**< of GLAY_SV_LENGTH and GLAY_SV_FIT_CONTENT_FN. */
} GLAY_NotesSize;

/** The sizes of a footnote area: its content box's width, and what its margins, borders and padding take of the height; and its `height`, `min-height` and `max-height`. */
typedef struct GLAY_NotesArea {
  GLAY_Unit width, outside;
  GLAY_Unit height, least, most;
  bool given, has_most;
  bool content_wide;           /**< One of its widths is of its content: `width` is then found from what is in it (page_notes.c), */
  GLAY_Unit available;         /**< within this, */
  GLAY_NotesSize across[3];    /**< and `width`, `min-width` and `max-width` (with `content_wide`). */
  bool top;                    /**< It is at the top of the page area. */
} GLAY_NotesArea;

/** How far a page's contents go past its area along the pages (page_reach.c). */
GLAY_Result glay__page_reach(const GLAY_FlowProps * props, const GLAY_Allocator * a, const GLAY_Fragment * area, GLAY_PageReach * out, GLAY_Error * error);

/** The margin boxes of a page that is being laid out, before they are the page's. */
typedef struct GLAY_PageMargins {
  GLAY_PageRecord now;
  GLAY_LayoutRefusal * refusals; /**< What was refused in them, in making them or in laying them out. */
  size_t refusal_count, refusal_cap;
  GLAY_LayoutResult ** noted;    /**< What is in the footnote area, and how far down in its content box. */
  GLAY_Unit * noted_at;
  size_t noted_count;
  GLAY_Unit notes_width;         /**< The box's width, where that is of its content; */
  GLAY_Unit notes_above;         /**< what the area takes of the top of the page area, 0 where it is at the foot; */
  bool notes_content_wide, notes_at_top;
  GLAY_Unit notes_height;        /**< That box's height. */
  GLAY_Unit notes_top;           /**< Where the area's margin box begins, from the top of the page area (glay__page_notes_place()). */
  struct GLAY_FloatLaid * floats; /**< The page floats of the page, as laid out; */
  size_t float_count;
  GLAY_Unit floats_top, floats_foot; /**< what those at its top and at its foot take of the page area. */
} GLAY_PageMargins;

/** One axis of a page box: the page, its two margins, its padding and border together, and what is left for the page area. */
typedef struct GLAY_PageAxis {
  GLAY_Unit page, start, end, edges, content;
} GLAY_PageAxis;

/** `page-margin-safety` (CSS Paged Media 3), of a page or a margin box, and what it adds or sees to at a side of the sheet. */
typedef struct GLAY_PageSafety {
  bool clamp, add;
  GLAY_Unit inset[4]; /**< By GMARK_CSS_Side. */
} GLAY_PageSafety;

GLAY_Result glay__page_safety(GLAY_Context * c, GLAY_Pseudo area, const GMARK_CSS_Computed_Style * style, GLAY_PageSafety * out, GLAY_Error * error);
/** The used value of a margin that is `margin` without it, at `side` of the sheet. */
GLAY_Unit glay__page_safe(const GLAY_PageSafety * safety, int side, GLAY_Unit margin, bool * clamped);

/** Set the mode up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__page_modes_init(GLAY_PageModes * modes, const GLAY_BlockModeData * base);

/** One page being laid out: what was asked, and what the layout found beside its result. */
typedef struct GLAY_Paging {
  const GLAY_PageInput * in;
  GMARK_CSS_Page_Context context;
  GLAY_Unit width, height; /**< The page box's, before it is turned. */
  int32_t rotation;
  GLAY_PageSheet sheet;
  GLAY_BreakToken * next;  /**< A reference. */
  bool stands;
  uint64_t made, styled;
} GLAY_Paging;

/**
 * Lay out the page `c` is laying out (its `paging`), once its boxes are made. `*out`: a result whose fragment is the page box's.
 */
GLAY_Result glay__page_lay_out(GLAY_Context * c, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error);

/**
 * The page area of page 1, which `c` is laying out: a width and a height. Without the document's boxes it is that of a page
 * whose name and side nothing has set.
 */
GLAY_Result glay__page_first_area(GLAY_Context * c, GLAY_Unit size[2], GLAY_Error * error);

/** Where the page `c` is laying out begins in the walk of the document's counters; `on` is its page area, NULL for a blank page. */
uint64_t glay__page_counters_point(const GLAY_Context * c, const GLAY_Fragment * on);
/**
 * The counter properties of a page of the style `style` that begins `at` there: the counters of page contexts are `before` before it (NULL:
 * page 1) and `*after` after it, and its margin boxes begin with `*shown`.
 */
GLAY_Result glay__page_counters_step(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * before, const GMARK_CSS_Computed_Style * style,
    GLAY_PageCounters * after, GLAY_PageCounters * shown, GLAY_Error * error);
/** Set the context's `page_counters` up for one margin box of the style `style`, from `*all` (empty at first), which must outlive its text. */
GLAY_Result glay__page_counters_margin(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * shown, const GMARK_CSS_Computed_Style * style, GLAY_PageCounters * all,
    GLAY_Error * error);
void glay__page_counters_free(const GLAY_Allocator * a, GLAY_PageCounters * list);

/**
 * Make the margin boxes of the page `c` is laying out, with its style `style`: "A page-margin box is
 * generated if and only if the computed value of its 'content' property is not 'none'" (CSS Paged Media 3). `on`: its page area, NULL for a blank page.
 */
GLAY_Result glay__page_margins_make(GLAY_Context * c, const GLAY_Fragment * on, const GMARK_CSS_Computed_Style * style, GLAY_PageMargins * out,
    GLAY_Error * error);
/** Lay them out in the margins of the page and add them to `builder`, the page's. */
GLAY_Result glay__page_margins_lay(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_PageAxis * x, const GLAY_PageAxis * y,
    GLAY_FragmentBuilder * builder, bool * clamped, GLAY_Error * error);
/**
 * What a margin box's string() is (GLAY_GenContent::named): its `user`. `texts` holds the text of each, for glay__page_texts_free().
 */
typedef struct GLAY_PageText GLAY_PageText;
typedef struct GLAY_PageStrings {
  GLAY_Context * c;
  const GLAY_PageCounters * now; /**< The counters of page contexts on this page. */
  GLAY_PageText ** texts;
} GLAY_PageStrings;
/** Which of the page's values string() and element() ask for. */
typedef enum GLAY_PageWhich { GLAY_PAGE_FIRST, GLAY_PAGE_START, GLAY_PAGE_LAST, GLAY_PAGE_FIRST_EXCEPT } GLAY_PageWhich;
/** The name in a string() or an element(), and which of its values; NULL: none. */
const GMARK_CSS_Value * glay__page_string_name(const GMARK_CSS_Value * function, GLAY_PageWhich * which);
/** What string() of `name` is on this page: `*text` and `*length` are left where it has no value. */
GLAY_Result glay__page_string_of(const GLAY_PageStrings * in, const char * name, size_t name_length, GLAY_PageWhich which, const char ** text, size_t * length, GLAY_Error * error);
GLAY_Result glay__page_string(void * user, const GMARK_CSS_Value * function, const char ** text, size_t * length, GLAY_Error * error);
void glay__page_texts_free(const GLAY_Allocator * a, GLAY_PageText * texts);
/** Where an element is in the document, whether or not it has a box. */
typedef struct GLAY_PagePlace {
  const GLAY_Box * box;    /**< The element's, or that of what it is in; NULL: none. */
  uint64_t at;             /**< The point of the document's counters after its own properties. */
  const GLAY_Box * around; /**< The block container it is in. */
  uint32_t page;           /**< The page it begins on; 0: none so far. */
  bool inside;             /**< It has no box and is what is in it (`display: contents`). */
  bool sought;             /**< `after` is known: */
  const GLAY_Box * after;  /**< of an element with no box in a block container of blocks, the box it would come after. */
} GLAY_PagePlace;
/** The pseudo-element that a string() of the document is in: the `user` of glay__page_use(), which is its GLAY_GenContent::named (page_uses.c). */
typedef struct GLAY_PageUse {
  GLAY_Context * c;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  GLAY_PagePlace place;
} GLAY_PageUse;
GLAY_Result glay__page_use(void * user, const GMARK_CSS_Value * function, const char ** text, size_t * length, GLAY_Error * error);
/** The places of the uses, slot by slot of their table. */
size_t glay__page_uses_slots(const GLAY_Context * c);
void glay__page_uses_places(GLAY_Context * c, size_t slot, void (*fn)(void * user, GLAY_PagePlace * place), void * user);
/** The page is laid out, and what is on it is known (glay__page_names_find()): find what the uses on it show. */
GLAY_Result glay__page_uses_find(GLAY_Context * c, const GLAY_PageCounters * now, GLAY_Error * error);
/** One pair of a `string-set`, a running element or a footnote. */
struct GLAY_PageName {
  GLAY_Node node;
  GLAY_Pseudo pseudo;                /**< A running element can be a pseudo-element of it. */
  GMARK_CSS_Computed_Style * style;  /**< The element's, a reference: `name` and `value` are in it. */
  const GMARK_CSS_Value * name;      /**< NULL for a footnote. */
  const GMARK_CSS_Value * value;     /**< Its `<content-list>`; NULL: none, but it is taken out of the flow. */
  size_t value_count;
  GLAY_PagePlace place;              /**< A footnote's is its call's. */
  bool footnote;
  size_t outer;                      /**< It is in the footnote that is one less than this in the list; 0: in none. */
  bool floated;                      /**< A page float: `name` is NULL, `place` its anchor's, */
  bool column;                       /**< (its float reference is the column its anchor is in, not the page;) */
  uint8_t snapped;                   /**< (one more than the way it goes, where it is one that snaps;) */
  uint32_t on;                       /**< (the page that shows it, where one does;) what is in it (`outer`) is on that page, */
  uint32_t taken;                    /**< and the page that took it, to show it or to leave it for a later one; 0: none has. */
  char * letter;                     /**< Of a floated ::first-letter, which `style` is that of: its text, owned, of `letter_length` bytes; */
  size_t letter_length;              /**< and the version of the style. */
  uint64_t letter_version;
};
/** Where the `i`th target of the cross-references is, NULL while that is not known; how many there are. */
size_t glay__page_refs_places(GLAY_Context * c, size_t i, GLAY_PagePlace ** out);
/** The text of element `n`, of the style `style`, as `string-set` has it: `what` is "text", "first-letter", "before", "after" or "marker".
    `*out` is the caller's to free, with the context's allocator. */
GLAY_Result glay__page_text(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * what, char ** out, size_t * length, GLAY_Error * error);
/** A page float as a page shows it. */
typedef struct GLAY_FloatLaid {
  size_t name;
  GLAY_LayoutResult * laid;
  GLAY_Unit at, extent; /**< Its offset in its band, and what of the page area it takes. */
  bool foot;
  /* One at a side of the page (inline-start, inline-end): `at` is from that side, to its margin box, of the width `wide`. */
  bool side, right;
  GLAY_Unit wide;
  GLAY_Unit line; /**< Where `laid`, which is as wide as the line, goes along it from the page area's line-left. */
} GLAY_FloatLaid;
/** What the document wraps around on the page: the floats at its sides (GLAY_Context::side_floats), in an area `height` high for it. A reference in
    `*out`, NULL for none. */
GLAY_Result glay__page_sides_wrap(GLAY_Context * c, GLAY_Unit width, GLAY_Unit height, struct GLAY_WrapContext ** out, GLAY_Error * error);
/** As glay__page_notes_settle(), with the page's floats taken first: `*room` is what is left for the document between them. */
GLAY_Result glay__page_floats_settle(GLAY_Context * c, const GLAY_Environment * env, const GMARK_CSS_Computed_Style * style, GLAY_Unit width, GLAY_Unit height,
    bool spread, bool document, GLAY_PageMargins * margins, GLAY_LayoutResult ** out, GLAY_Unit * room, bool * clamped, GLAY_Error * error);
/** Put the page's floats in `page`, whose page area is `area`. */
GLAY_Result glay__page_floats_place(const GLAY_Context * c, GLAY_PageMargins * margins, const GLAY_LogicalRect * area, GLAY_FragmentBuilder * page,
    bool * clamped, GLAY_Error * error);
void glay__page_floats_free(GLAY_Context * c, GLAY_PageMargins * margins);
/** Let go of the page floats of columns that `hook` keeps. */
void glay__column_floats_free(struct GLAY_ColumnNoteHook * hook);
/** Note which of the page floats of columns are shown in `f`, of the page's area. */
void glay__column_floats_shown(GLAY_Context * c, const GLAY_Fragment * f);
/** Whether the anchor of the page float `name`, in the column flow `flow`, is in `column`, a fragment of it. */
GLAY_Result glay__page_anchor_in(GLAY_Context * c, const GLAY_Box * flow, const GLAY_Fragment * column, size_t name, bool * in, GLAY_Error * error);
/** What `base` (NULL: nothing) wraps around, and the floats at the sides among `floats`, in an area of `width` by `height`. A reference in `*out`. */
GLAY_Result glay__floats_wrap(GLAY_Context * c, const GLAY_FloatLaid * floats, size_t count, struct GLAY_WrapContext * base, GLAY_Unit width,
    GLAY_Unit height, struct GLAY_WrapContext ** out, GLAY_Error * error);
/** Forget what was found of the floats that snap, when the styles or the size of the pages change. */
void glay__page_snaps_clear(GLAY_Context * c);
/** Find the first box in `f`, the document on a page whose area is `width` by `height` and in which it begins `above` down, that snaps to an edge
    of its float reference: it is floated in the pages laid out next, which are then not settled. */
GLAY_Result glay__page_snaps_find(GLAY_Context * c, const GLAY_Fragment * f, GLAY_Unit width, GLAY_Unit height, GLAY_Unit above, GLAY_Error * error);
void glay__page_floats_record_free(GLAY_Context * c, GLAY_PageRecord * record);
/** Find which of the named strings the running elements and the targets of cross-references are on the page `c` is laying out; `on` is its page area, NULL for a blank page. */
GLAY_Result glay__page_names_find(GLAY_Context * c, const GLAY_Fragment * on, GLAY_Error * error);
struct GLAY_RunningIn;
/** The running element that `function`, an element(), places on it, and the point of the document's counters before it; whether there is one. */
bool glay__page_running_in(const GLAY_Context * c, const GMARK_CSS_Value * function, struct GLAY_RunningIn * out, uint64_t * at);
/**
 * Set the context's `name_counters` up for the `<content-list>` of a named string set at `at`: the document's counters there, and what the document has
 * none of as the page context has it (`page`). `*all` as for glay__page_counters_margin().
 */
GLAY_Result glay__page_counters_string(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * page, const GMARK_CSS_Value * list, size_t count,
    GLAY_PageCounters * all, GLAY_Error * error);
/** Set the context's `page_counters` up for a running element that was at `at`: the document's counters there, and in them those of the page, without the one
    of the name `but` (NULL: with all, and `pages` counts as read). */
GLAY_Result glay__page_counters_running(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * shown, const char * but, GLAY_PageCounters * all, GLAY_Error * error);

/**
 * Lay out the document's part on the page `c` is laying out, whose page area is `width` by `height`, with its footnotes and what the page before left of
 * those before it. `*out` is that part (glay__page_area()), in the first `*room` of the page area; NULL where there is none: with `document` false, or where
 * footnotes take the page. The footnotes and their area are left in `margins`.
 */
GLAY_Result glay__page_notes_settle(GLAY_Context * c, const GLAY_Environment * env, const GMARK_CSS_Computed_Style * style, GLAY_Unit width, GLAY_Unit height,
    bool spread, bool document, GLAY_PageMargins * margins, GLAY_LayoutResult ** out, GLAY_Unit * room, bool * clamped, GLAY_Error * error);
/** The sizes of the footnote area `box` in a page area `width` by `height` (page_margin.c); and the area itself in `builder`, the page's, at the foot of its page
    area, which is at `area`. */
GLAY_Result glay__page_notes_room(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_Box * box, GLAY_Unit width, GLAY_Unit height,
    GLAY_NotesArea * out, bool * clamped, GLAY_Error * error);
/** The area's fragment and where it goes in `area`, with its used margins by side; `margins` has footnotes in it. */
GLAY_Result glay__page_notes_box(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_LogicalRect * area, GLAY_Fragment ** out,
    GLAY_LogicalOffset * at, GLAY_Unit used[4], bool * clamped, GLAY_Error * error);
GLAY_Result glay__page_notes_place(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_LogicalRect * area, GLAY_FragmentBuilder * builder,
    bool * clamped, GLAY_Error * error);
void glay__page_notes_free(GLAY_Context * c, GLAY_PageRecord * record);
/** The document's part on this page (page.c), in a page area `width` by `height`: from `from`, NULL for its start. `spread`: a spread ends with it; `followed`:
    pages follow though it ends here. */
GLAY_Result glay__page_area(GLAY_Context * c, const GLAY_Environment * env, GLAY_Unit width, GLAY_Unit height, bool spread, bool followed, const GLAY_BreakToken * from,
    GLAY_LayoutResult ** out, GLAY_Error * error);

/** Free what `margins` still holds; and what `record` does. */
void glay__page_margins_free(GLAY_Context * c, GLAY_PageMargins * margins);
void glay__page_record_free(GLAY_Context * c, GLAY_PageRecord * record);

/** Free the boxes of pages, which are no part of the document's tree, with their styles. */
void glay__page_boxes_free(GLAY_Context * c);

/** glay_context_layout() of one page (context.c). */
/** Once a document's last page is laid out: let go of the measure results its boxes keep. The pages are done with them, and
    laying them out again measures again. */
void glay__context_forget_measures(GLAY_Context * c);

GLAY_Result glay__context_page(GLAY_Context * c, GLAY_Paging * paging, const GLAY_Environment * env, GLAY_LayoutResult ** out,
    GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_PAGE_INTERNAL_H
