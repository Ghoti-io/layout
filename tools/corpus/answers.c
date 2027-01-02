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

/*
 * Layout's answers to the corpus (design.md §11): `answers [--ratio R] FONTS FONTS_DIR CASES_DIR IMAGES_DIR [WIDTH HEIGHT]
 * ENGINE=AUTO,THIN...` lays out every CASES_DIR/<name>.html, in name order, in a viewport of WIDTH by HEIGHT CSS px
 * (1280 by 800, the recordings' viewport, by default), once in each ENGINE's environment: with scrollbars AUTO CSS px
 * thick, and THIN for `scrollbar-width: thin` (the browser's own, which `corpus.py scrollbars` reads from its
 * recording). Text is set in the fonts the table FONTS (tools/fonts/FONTS) pins, each loaded from FONTS_DIR
 * (third_party/fonts, where tools/fonts/fetch.sh puts them and the Makefile checks them by their SHA-256 before running
 * this). R is the device pixel ratio, 1 by default. It writes what corpus.py reads:
 *
 *   #{"unit": 64 * R, "scrollbar": {ENGINE: [AUTO, THIN], ...}}
 *   {"case": NAME, ENGINE: ANSWER, ...}   or   {"case": NAME, "refused": WHY}
 *
 * where each ANSWER is {"viewport": [W, H], "icb": [W, H], "page": [W, H], "boxes": [[ID, X, Y, WIDTH, HEIGHT], ...],
 * "scrollers": [[ID, SCROLL_WIDTH, SCROLL_HEIGHT, CLIENT_WIDTH, CLIENT_HEIGHT, CLIENT_LEFT, CLIENT_TOP], ...]}: the
 * viewport it was laid out in, the initial containing block (the viewport less its scrollbars), the viewport's
 * scrolling area, and, as CSSOM View reports them, each scroll container's scrolling area and scrollport.
 *
 * The boxes are every element with an `id`, in document order, as the driver measures them: the border box in the
 * initial containing block, physical, in 1/64 device px (so UNIT to a CSS px), and for an element with several fragments (an inline box broken
 * across lines) the smallest rectangle holding all of them, as getBoundingClientRect() unions an element's client
 * rects; an inline box split around a block holds that block too (counts_toward()). A box under a transform, its own or
 * an ancestor's, is the smallest rectangle of whole 1/64 px holding its border box mapped through them, as
 * getBoundingClientRect() maps an element's border box through its accumulated transformation matrix (CSS Transforms 2,
 * 6, each element's flattened as `transform-style: flat` flattens it, and the parent's perspective with it). An element that generates no box is [ID, 0, 0, 0, 0], which is what a browser's getBoundingClientRect()
 * gives it. A case is laid out by the reporting form of the context, so
 * every refusal in it is named, and a case with any refusal is answered with them all instead of with boxes: a
 * partial layout is never offered as an answer. A scroll container is a box with an `id` whose fragment is one
 * (glay_fragment_scroll()); its values are its scrolling area's size and its scrollport's (glay_fragment_scrolling_area()),
 * physical, and the scrollport's offset in its border box, each unscaled (divided by the element's effective zoom), as
 * CSS Viewport 1 has CSSOM View report them.
 *
 * Each case is parsed by Markup's HTML parser and styled with the HTML Standard's user-agent sheet (its quirks
 * sheet as well for a document in quirks mode), the CSS modules' own user-agent rules (the ::marker rules of CSS
 * Lists 3, which both browsers have: `unicode-bidi: isolate`, `font-variant-numeric: tabular-nums`, `white-space:
 * pre`, `text-transform: none`), its presentational hints (which give `body` its 8px margins), and the case's own
 * <style> elements, as a browser styles a page. A <link> stylesheet is not
 * fetched: the corpus links only the pinned Ahem's @font-face sheet, which sets no layout property, and a case that
 * sets text in another pinned font declares its @font-face in its own <style>, by the family FONTS gives it. Each
 * font is given to the context by that family: a query is answered with the pinned families it names, in its order
 * (so a character the first lacks falls back to the next, as in a browser), and a query naming none of them has no
 * face, so text set in any other family is refused (`font-family: no face matches`) rather than set in a font the
 * browsers did not use. A @font-face rule whose file is /fonts/math/NAME is loaded from FONTS_DIR/math/ for its document
 * (load_page_fonts()). The same table answers markup's font-metric callbacks (font_metrics.h), so `ex`, `ch`, `cap`
 * and `lh` are the pinned font's, and a unit of a font it has no face for is refused rather than assumed. Each case's
 * elements have their content language from `lang` (the markup tree's), as in a browser.
 *
 * Images are what this program measures as the caller (the styled tree's `replaced` and `image`), from IMAGES_DIR,
 * where tools/corpus/images.py has written the files the driver serves at /images/: an HTML `img` whose `src` is
 * /images/<name>, and a `url(/images/<name>)` in `content` or `list-style-image`. A PNG's natural size is its pixel
 * size (IHDR); a JPEG's its frame's (SOF0), turned by its EXIF orientation; an SVG's its root's `width` and `height`
 * in px, its ratio theirs or else its `viewBox`'s. Each is read as a browser's decoder reads it, and only as far as the
 * files images.py writes need: a file that is missing, or that this cannot read, is an image that failed to load. An
 * `img` with any other `src` (or none) is not replaced, so a case that has one is answered with what layout makes of
 * that, and differs from the browsers'. On a web-platform-tests page (below) an `img` with no `src` and no alternative
 * text is a replaced element of no natural size, as HTML has it, and so are `iframe` and `embed`, and an outermost `svg`
 * is one of its attributes' size.
 *
 * `answers --check-layout ROOT FONTS FONTS_DIR PAGE [--select SELECTOR]... ENGINE=AUTO,THIN` lays one web-platform-tests
 * page of the checkout ROOT out in its 800 by 600 px viewport and writes what tools/wpt/checklayout.py judges its
 * check-layout-th.js assertions by: for each element an assertion reads (each SELECTOR's matches, their subtrees and their
 * parents, and there only one with a `data-` attribute), the CSSOM View values, in 1/64 px. Its linked style sheets and
 * images are read from the checkout, and a family no pinned font has is set in Lato, as a browser has a font for every
 * name (layout-paint's reftest harness does the same).
 */

/* The cases are listed with readdir(), which on a 32-bit host fails for a file system's 64-bit inode numbers unless
   the program asks for them. */
#define _FILE_OFFSET_BITS 64

#include <ghoti.io/font/blob.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/tree.h>
#include <ghoti.io/math/basic.h>

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void die(const char * what, const char * detail) {
  fprintf(stderr, "answers: %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
  exit(1);
}

static void * xrealloc(void * p, size_t n) {
  void * q = realloc(p, n ? n : 1);
  if (!q) {
    die("out of memory", NULL);
  }
  return q;
}

static int by_name(const void * a, const void * b) {
  return strcmp(*(const char * const *)a, *(const char * const *)b);
}

static char * read_file(const char * path, size_t * len) {
  FILE * f = fopen(path, "rb");
  char * data = NULL;
  size_t n = 0, cap = 0;
  if (!f) {
    die(path, strerror(errno));
  }
  for (;;) {
    size_t got;
    if (n == cap) {
      cap = cap ? cap * 2 : 4096;
      data = (char *)xrealloc(data, cap);
    }
    got = fread(data + n, 1, cap - n, f);
    n += got;
    if (got == 0) {
      break;
    }
  }
  if (ferror(f)) {
    die(path, "read error");
  }
  fclose(f);
  *len = n;
  return data;
}

/* A JSON string: the characters JSON requires escaped, escaped; everything else as it is (UTF-8 passes through). */
/* Whether an element whose `content-visibility` is `auto` is relevant to the user (CSS Containment 2, 4.1): the pinned
   browsers determine it from the element's proximity to the viewport before the first frame, and the cases put every
   such element inside the viewport, so it is. */
static bool on_screen(void * user, const void * element, int pseudo) {
  (void)user;
  (void)element;
  (void)pseudo;
  return true;
}

/* Where the answers are written: stdout, or an engine's answer held until every engine has been laid out (answer()). */
static FILE * g_out;

/* The device pixels of a CSS px (`--ratio`): what a case declares is in CSS px, and what layout gives is in 1/64 device px. */
static double g_ratio = 1;

static void json_string(const char * s, size_t n) {
  fputc('"', g_out);
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"' || c == '\\') {
      fprintf(g_out, "\\%c", c);
    } else if (c < 0x20) {
      fprintf(g_out, "\\u%04x", c);
    } else {
      fputc(c, g_out);
    }
  }
  fputc('"', g_out);
}

/* ---- the fonts: the pinned families, by name ---- */

enum { MAX_FAMILIES = 32 };

static struct {
  char family[128];
  GFNT_Blob * blob;
  GFNT_Face * face;
} g_fonts[MAX_FAMILIES];
static size_t g_font_count;
/* The face lists the answers give, one per set of families in an order: kept until the program ends, as the context
   keeps an answer. */
static const GFNT_Face ** g_lists[64];
static size_t g_list_count;

/* A web-platform-tests page: the checkout's root and the page's directory; `g_wpt_root` NULL for the corpus. */
static const char * g_wpt_root;
static char g_wpt_dir[4096];

/* The elements the page's checkLayout() calls name, for a checkLayout run. */
static const char * g_selectors[64];
static size_t g_selector_count;

static GLAY_Result match_pinned(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) {
  const GFNT_Face * found[MAX_FAMILIES];
  size_t n = 0;
  (void)user;
  (void)error;
  out->variations = NULL;
  out->count = 0;
  out->faces = NULL;
  for (size_t i = 0; i < query->family_count; i++) {
    for (size_t k = 0; k < g_font_count; k++) {
      bool dup = false;
      for (size_t m = 0; m < n; m++) {
        dup = dup || found[m] == g_fonts[k].face;
      }
      if (!dup && n < MAX_FAMILIES && strcasecmp(query->families[i], g_fonts[k].family) == 0) {
        found[n++] = g_fonts[k].face;
      }
    }
  }
  /* The font of a query that names none here: the table's one of the family `*`, or for a web-platform-tests page Lato. */
  for (size_t k = 0; !n && k < g_font_count; k++) {
    if (strcmp(g_fonts[k].family, "*") == 0 || (g_wpt_root && strcmp(g_fonts[k].family, "Lato") == 0)) {
      found[n++] = g_fonts[k].face;
    }
  }
  if (!n) {
    return GLAY_OK;
  }
  for (size_t l = 0; l < g_list_count; l++) {
    size_t m = 0;
    while (m < n && g_lists[l][m] == found[m]) {
      m++;
    }
    if (m == n && !g_lists[l][n]) {
      out->faces = g_lists[l];
      out->count = n;
      return GLAY_OK;
    }
  }
  if (g_list_count == sizeof g_lists / sizeof g_lists[0]) {
    die("the fonts", "more lists of pinned families than answers.c keeps");
  }
  g_lists[g_list_count] = (const GFNT_Face **)xrealloc(NULL, sizeof *found * (n + 1));
  memcpy(g_lists[g_list_count], found, sizeof *found * n);
  g_lists[g_list_count][n] = NULL;
  out->faces = g_lists[g_list_count++];
  out->count = n;
  return GLAY_OK;
}

/* Where the pinned fonts are, and how many of g_fonts are for every document. */
static const char * g_fonts_dir;
static size_t g_font_common;

/* The fonts that the @font-face rules of a document name under /fonts/math/, for that document alone: a page captured from
   web-platform-tests (capture.py) brings its own, and several give theirs one name. A rule is read as those pages write it. */
static void load_page_fonts(const char * html, const char * file) {
  static const char src[] = "url(\"/fonts/math/";
  for (const char * at = strstr(html, "@font-face"); at; at = strstr(at + 1, "@font-face")) {
    const char * end = strchr(at, '}'), * family = strstr(at, "font-family:"), * url = strstr(at, src);
    char path[4096];
    size_t n, name;
    if (!end || !family || family > end || !url || url > end) {
      continue; /* the style sheet's own, which names a pinned family */
    }
    family += strlen("font-family:");
    family += strspn(family, " \"'");
    url += sizeof src - 1;
    n = strcspn(family, ";\"'\n}");
    name = strcspn(url, "\"");
    if (g_font_count == MAX_FAMILIES || !n || n >= sizeof g_fonts[0].family || memchr(url, '/', name) ||
        (size_t)snprintf(path, sizeof path, "%s/math/%.*s", g_fonts_dir, (int)name, url) >= sizeof path) {
      die(file, "a @font-face rule that answers.c cannot keep");
    }
    if (gfnt_blob_create_file(path, NULL, NULL, &g_fonts[g_font_count].blob, NULL) != GFNT_OK ||
        gfnt_face_load(g_fonts[g_font_count].blob, 0, NULL, NULL, &g_fonts[g_font_count].face, NULL) != GFNT_OK) {
      die(path, "cannot be loaded as a font (tools/math-fonts/fetch.sh puts it there)");
    }
    memcpy(g_fonts[g_font_count].family, family, n);
    g_fonts[g_font_count++].family[n] = '\0';
  }
}

/* Free the fonts from `keep` on, and every list of faces, one of which may hold them. */
static void drop_fonts(size_t keep) {
  while (g_list_count) {
    free(g_lists[--g_list_count]);
  }
  while (g_font_count > keep) {
    g_font_count--;
    gfnt_face_free(g_fonts[g_font_count].face);
    gfnt_blob_destroy(g_fonts[g_font_count].blob);
  }
}

/* Load every font of the table (tab-separated: file, family, ...; `-` a style sheet, `#` a comment) from `dir`. */
static void load_fonts(const char * table, const char * dir) {
  FILE * f = fopen(table, "r");
  char line[2048], path[4096];
  if (!f) {
    die(table, strerror(errno));
  }
  while (fgets(line, sizeof line, f)) {
    char * file = line, * family, * end;
    if (line[0] == '#' || line[0] == '\n') {
      continue;
    }
    if (!(family = strchr(file, '\t')) || !(end = strchr(family + 1, '\t'))) {
      die(table, "a row is not file, family, ... tab-separated");
    }
    *family++ = '\0';
    *end = '\0';
    if (strcmp(family, "-") == 0) {
      continue;
    }
    if (g_font_count == MAX_FAMILIES || strlen(family) >= sizeof g_fonts[0].family) {
      die(table, "more fonts, or a longer family name, than answers.c keeps");
    }
    snprintf(path, sizeof path, "%s/%s", dir, file);
    if (gfnt_blob_create_file(path, NULL, NULL, &g_fonts[g_font_count].blob, NULL) != GFNT_OK ||
        gfnt_face_load(g_fonts[g_font_count].blob, 0, NULL, NULL, &g_fonts[g_font_count].face, NULL) != GFNT_OK) {
      die(path, "cannot be loaded as a font (tools/fonts/fetch.sh puts it there)");
    }
    memcpy(g_fonts[g_font_count].family, family, strlen(family) + 1);
    g_font_count++;
  }
  fclose(f);
  if (!g_font_count) {
    die(table, "no font");
  }
  g_fonts_dir = dir;
  g_font_common = g_font_count;
}

/* ---- the states a case declares (geometry_driver.mjs's header) ---------------------------------------------------- */

/* A scroll position: scrollLeft and scrollTop as CSSOM View has them, in 1/64 px, of the element `node`, or of the
   viewport (`node` NULL). `inline_offset` and `block_offset` are the same position as layout's view source says it, once
   a layout has given the scroll container its flow. */
typedef struct Scroll {
  char id[64]; /* "(viewport)" for the viewport */
  const GMARK_Tree_Node * node;
  int64_t declared_x, declared_y; /* as the case declares it */
  int64_t x, y;                   /* where it is: the nearest position its container has */
  GLAY_Unit inline_offset, block_offset;
  const GLAY_Fragment * fragment; /* the scroll container's, in the layout being read; NULL when it has none */
} Scroll;

typedef struct Restyle {
  GMARK_Tree_Node * node;
  const char * style; /* the declarations */
  size_t style_length;
  char * before; /* the attribute it replaces, NULL for none */
  size_t before_length;
} Restyle;

typedef struct HitPoint {
  int x, y;
} HitPoint;

/* How far sticky positioning shifts each fragment, from the scroll containers above it (glay_fragment_sticky_shifts()),
   in 1/64 px. */
typedef struct Shift {
  const GLAY_Fragment * fragment;
  int32_t x, y;
} Shift;

typedef struct Shifts {
  Shift * items;
  size_t count, cap;
} Shifts;

/* One `resolved` declaration: "ID PROPERTY...", or "ID::PSEUDO PROPERTY...". */
typedef struct Resolved {
  const GMARK_Tree_Node * node;
  char text[256];  /* the declaration, cut at each space */
  char pseudo[64]; /* "::before", or empty */
  size_t length;   /* of `text` */
} Resolved;

typedef struct Declared {
  Scroll * scrolls;
  size_t scroll_count;
  Restyle * restyles;
  size_t restyle_count;
  GLAY_PositionChoice * choices; /* recorded at the restyle */
  size_t choice_count;
  const GMARK_Tree_Node * root; /* the root element, which the view source is asked the viewport's position by */
  const char * unbuilt;         /* what answering the case takes that layout does not build yet, or NULL */
  struct HitPoint * hits;       /* the points the case asks what is at, in CSS px of the viewport */
  size_t hit_count;
  const GMARK_Tree_Node ** baselines; /* the elements whose baselines the case asks for */
  size_t baseline_count;
  const GMARK_Tree_Node ** fragments; /* the elements whose client rectangles the case asks for */
  size_t fragment_count;
  const GMARK_Tree_Node ** paged; /* the elements whose rectangles on the pages the case asks for */
  size_t paged_count;
  struct Resolved * resolved;   /* the resolved values the case asks for */
  size_t resolved_count;
  GMARK_CSSOM_Document * doc;   /* which answers them */
  GLAY_RememberedScroll * remembered; /* what the latest layout used, which the view source gives back, as a caller does */
  size_t remembered_count;
  Shifts anchors; /* how far each anchor-positioned box that compensates for scroll is shifted, in the latest layout */
  GMARK_CSS_Property_Id position_property, float_property;
} Declared;

/* The top layer the case being answered declares, in order (`<meta name="top-layer">`). */
typedef struct Top {
  const GMARK_Tree_Node * node;
  bool modal;
} Top;

static Top g_top[64];
static size_t g_top_count;

static const Top * top_of(const GMARK_Tree_Node * n) {
  for (size_t i = 0; i < g_top_count; i++) {
    if (g_top[i].node == n) {
      return &g_top[i];
    }
  }
  return NULL;
}

/* Positioned Layout 4: an element of the top layer gets the `overlay: auto` of the user agent. */
static bool in_top_layer(void * user, GMARK_CSS_Element_Handle element) {
  (void)user;
  return top_of((const GMARK_Tree_Node *)element) != NULL;
}

/* `:modal` and `:popover-open` of what showModal() and showPopover() showed. */
static uint64_t shown_state(void * user, const GMARK_Tree_Node * element) {
  const Top * t = top_of(element);
  (void)user;
  return !t ? 0 : t->modal ? GMARK_CSS_STATE_MODAL : GMARK_CSS_STATE_POPOVER_OPEN;
}

static const GMARK_Tree_Node * top_element(void * user, size_t index) {
  (void)user;
  return index < g_top_count ? g_top[index].node : NULL;
}

/* The next node in preorder below `top`, or NULL. */
static GMARK_Tree_Node * next_in_document(GMARK_Tree_Node * n) {
  GMARK_Tree_Node * next = gmark_tree_node_first_child(n);
  while (!next && n) {
    next = gmark_tree_node_next_sibling(n);
    if (!next) {
      n = gmark_tree_node_parent(n);
    }
  }
  return next;
}

static GMARK_Tree_Node * element_by_id(GMARK_Tree_Document * markup, const char * id, size_t length) {
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute a;
    if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(n, NULL, "id", &a) &&
        a.value_length == length && memcmp(a.value, id, length) == 0) {
      return n;
    }
  }
  return NULL;
}

/* Shows what the case declares in the top layer, before any style is computed: a modal dialog gets the `open`
   attribute showModal() sets. */
static void read_top_layer(GMARK_Tree_Document * markup, const char * file) {
  g_top_count = 0;
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute name, content;
    const char * local;
    char text[128], kind[16], id[64];
    GMARK_Tree_Node * e;
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    local = gmark_tree_element_local_name(n);
    if (!local || strcmp(local, "meta") != 0 || !gmark_tree_element_get_attribute(n, NULL, "name", &name) ||
        name.value_length != 9 || memcmp(name.value, "top-layer", 9) != 0 ||
        !gmark_tree_element_get_attribute(n, NULL, "content", &content)) {
      continue;
    }
    if (content.value_length >= sizeof text) {
      die("a top-layer declaration is too long", file);
    }
    memcpy(text, content.value, content.value_length);
    text[content.value_length] = '\0';
    if (sscanf(text, "%15s %63s", kind, id) != 2 || (strcmp(kind, "modal") != 0 && strcmp(kind, "popover") != 0) ||
        !(e = element_by_id(markup, id, strlen(id))) || g_top_count == sizeof g_top / sizeof g_top[0]) {
      die("not a top-layer declaration", file);
    }
    g_top[g_top_count].node = e;
    g_top[g_top_count].modal = strcmp(kind, "modal") == 0;
    g_top_count++;
    if (strcmp(kind, "modal") == 0 &&
        gmark_tree_element_set_attribute(e, NULL, NULL, "open", "", 0) != GMARK_TREE_OK) {
      die("could not open a dialog", file);
    }
  }
}

/* Reads the case's <meta> declarations (corpus.py checks their syntax). */
static Declared read_declarations(GMARK_Tree_Document * markup, const char * file) {
  Declared d;
  memset(&d, 0, sizeof d);
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    GMARK_Tree_Attribute name, content;
    const char * local;
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    local = gmark_tree_element_local_name(n);
    if (!d.root && local && strcmp(local, "html") == 0) {
      d.root = n;
    }
    if (!local || strcmp(local, "meta") != 0 || !gmark_tree_element_get_attribute(n, NULL, "name", &name) ||
        !gmark_tree_element_get_attribute(n, NULL, "content", &content)) {
      continue;
    }
    if (name.value_length == 9 && memcmp(name.value, "top-layer", 9) == 0) {
      continue; /* read_top_layer() */
    }
    else if (name.value_length == 3 && memcmp(name.value, "hit", 3) == 0) {
      HitPoint h;
      char text[64];
      if (content.value_length >= sizeof text) {
        die("a hit declaration is too long", file);
      }
      memcpy(text, content.value, content.value_length);
      text[content.value_length] = '\0';
      if (sscanf(text, "%d %d", &h.x, &h.y) != 2 || h.x < 0 || h.y < 0 || h.x > 1000000 || h.y > 1000000) {
        die("not a hit declaration", file);
      }
      d.hits = (HitPoint *)xrealloc(d.hits, sizeof *d.hits * (d.hit_count + 1));
      d.hits[d.hit_count++] = h;
    }
    else if (name.value_length == 8 && memcmp(name.value, "baseline", 8) == 0) {
      const GMARK_Tree_Node * e = element_by_id(markup, content.value, content.value_length);
      if (!e) {
        die("a baseline declaration names no element", file);
      }
      d.baselines = (const GMARK_Tree_Node **)xrealloc(d.baselines, sizeof *d.baselines * (d.baseline_count + 1));
      d.baselines[d.baseline_count++] = e;
    }
    else if (name.value_length == 9 && memcmp(name.value, "fragments", 9) == 0) {
      for (size_t from = 0, to; from < content.value_length; from = to + 1) {
        const GMARK_Tree_Node * e;
        for (to = from; to < content.value_length && content.value[to] != ' '; to++) {
        }
        if (!(e = element_by_id(markup, content.value + from, to - from))) {
          die("a fragments declaration names no element", file);
        }
        d.fragments = (const GMARK_Tree_Node **)xrealloc(d.fragments, sizeof *d.fragments * (d.fragment_count + 1));
        d.fragments[d.fragment_count++] = e;
      }
    }
    else if (name.value_length == 4 && memcmp(name.value, "page", 4) == 0) {
      size_t at = 0;
      while (at < content.value_length) {
        size_t end = at;
        char id[64];
        while (end < content.value_length && content.value[end] != ' ') {
          end++;
        }
        if (end > at) {
          GMARK_Tree_Node * e = NULL;
          int n = snprintf(id, sizeof id, "#%.*s", (int)(end - at), content.value + at);
          if (n < 0 || (size_t)n >= sizeof id ||
              gmark_tree_query_selector(gmark_tree_document_root(markup), id, (size_t)n, NULL, &e, NULL) != GMARK_TREE_OK || !e) {
            die("a page declaration names no element", file);
          }
          d.paged = (const GMARK_Tree_Node **)xrealloc(d.paged, sizeof *d.paged * (d.paged_count + 1));
          d.paged[d.paged_count++] = e;
        }
        at = end + 1;
      }
    }
    else if (name.value_length == 9 && memcmp(name.value, "page-mark", 9) == 0) {
      d.unbuilt = "a color on a page (7.PT4)"; /* (layout paints nothing) */
    }
    else if (name.value_length == 8 && memcmp(name.value, "resolved", 8) == 0) {
      Resolved rv;
      char * space, * colons;
      memset(&rv, 0, sizeof rv);
      if (content.value_length >= sizeof rv.text) {
        die("a resolved declaration is too long", file);
      }
      memcpy(rv.text, content.value, content.value_length);
      rv.length = content.value_length;
      for (size_t i = 0; i < rv.length; i++) {
        if (rv.text[i] == ' ') {
          rv.text[i] = '\0';
        }
      }
      space = rv.text + strlen(rv.text);
      if (space == rv.text + rv.length) {
        die("a resolved declaration names no property", file);
      }
      colons = strstr(rv.text, "::");
      if (colons && (size_t)snprintf(rv.pseudo, sizeof rv.pseudo, "%s", colons) >= sizeof rv.pseudo) {
        die("a resolved declaration's pseudo-element is too long", file);
      }
      rv.node = element_by_id(markup, rv.text, colons ? (size_t)(colons - rv.text) : strlen(rv.text));
      if (!rv.node) {
        die("a resolved declaration names no element", file);
      }
      d.resolved = (Resolved *)xrealloc(d.resolved, sizeof *d.resolved * (d.resolved_count + 1));
      d.resolved[d.resolved_count++] = rv;
    }
    else if (name.value_length == 6 && memcmp(name.value, "scroll", 6) == 0) {
      Scroll sc;
      long x, y;
      memset(&sc, 0, sizeof sc);
      if (content.value_length >= sizeof sc.id + 32) {
        die("a scroll declaration is too long", file);
      }
      {
        char text[sizeof sc.id + 32];
        memcpy(text, content.value, content.value_length);
        text[content.value_length] = '\0';
        if (sscanf(text, "%63s %ld %ld", sc.id, &x, &y) != 3 || labs(x) > 1000000 || labs(y) > 1000000) {
          die("not a scroll declaration", file);
        }
      }
      /* A scroll position is on whole device px. */
      sc.declared_x = (int64_t)gmath_floor((double)x * g_ratio + 0.5) * 64;
      sc.declared_y = (int64_t)gmath_floor((double)y * g_ratio + 0.5) * 64;
      if (strcmp(sc.id, "(viewport)") != 0 && !(sc.node = element_by_id(markup, sc.id, strlen(sc.id)))) {
        die("a scroll declaration names no element", file);
      }
      d.scrolls = (Scroll *)xrealloc(d.scrolls, sizeof *d.scrolls * (d.scroll_count + 1));
      d.scrolls[d.scroll_count++] = sc;
    }
    else if (name.value_length == 7 && memcmp(name.value, "restyle", 7) == 0) {
      const char * space = (const char *)memchr(content.value, ' ', content.value_length);
      size_t id_length = space ? (size_t)(space - content.value) : content.value_length;
      Restyle rs;
      memset(&rs, 0, sizeof rs);
      rs.node = element_by_id(markup, content.value, id_length);
      if (!rs.node) {
        die("a restyle names no element", file);
      }
      rs.style = space ? space + 1 : "";
      rs.style_length = space ? content.value_length - id_length - 1 : 0;
      d.restyles = (Restyle *)xrealloc(d.restyles, sizeof *d.restyles * (d.restyle_count + 1));
      d.restyles[d.restyle_count++] = rs;
    }
  }
  return d;
}

/* The declared scroll position of `node`'s scroll container, for scroll-state container queries. */
static bool scroll_state(void * user, const void * node, int pseudo, GLAY_ScrollState * out) {
  const Declared * d = (const Declared *)user;
  if (pseudo != GLAY_PSEUDO_NONE) {
    return false;
  }
  for (size_t i = 0; i < d->scroll_count; i++) {
    const Scroll * sc = &d->scrolls[i];
    if (node == (const void *)(sc->node ? sc->node : d->root)) {
      out->inline_offset = sc->inline_offset;
      out->block_offset = sc->block_offset;
      return true;
    }
  }
  return false;
}

/* Gives each restyled element its declared `style` attribute, or with `back` the one it had, and tells the context. */
static void restyle(GMARK_CSSOM_Markup_Binding * binding, GMARK_CSSOM_Document * doc, GLAY_Context * context,
    Declared * declared, bool back, const char * file) {
  /* The position options the first layout used are recorded before the restyle, as a browser does when it delivers
     resize observations (CSS Anchor Positioning 1, "Applying Position Fallback"), and taken back with it. */
  size_t n_choices = declared->choice_count;
  const GLAY_PositionChoice * choices = back ? NULL : glay_context_position_choices(context, &n_choices);
  if (!back) {
    declared->choices = (GLAY_PositionChoice *)xrealloc(declared->choices, sizeof *choices * (n_choices + 1));
    if (n_choices) {
      memcpy(declared->choices, choices, sizeof *choices * n_choices);
    }
    declared->choice_count = n_choices;
  }
  GLAY_Change * changes = (GLAY_Change *)xrealloc(NULL, sizeof *changes * (declared->restyle_count + n_choices));
  GLAY_Error error;
  for (size_t n = 0; n < declared->restyle_count; n++) {
    Restyle * rs = &declared->restyles[back ? declared->restyle_count - 1 - n : n];
    const char * value = back ? rs->before : rs->style;
    size_t length = back ? rs->before_length : rs->style_length;
    if (!back) {
      GMARK_Tree_Attribute a;
      free(rs->before);
      rs->before = NULL;
      if (gmark_tree_element_get_attribute(rs->node, NULL, "style", &a)) {
        rs->before = (char *)xrealloc(NULL, a.value_length + 1);
        memcpy(rs->before, a.value, a.value_length);
        rs->before_length = a.value_length;
      }
    }
    if (value) {
      if (gmark_tree_element_set_attribute(rs->node, NULL, NULL, "style", value, length) != GMARK_TREE_OK) {
        die("a restyle could not be applied", file);
      }
    }
    else {
      gmark_tree_element_remove_attribute(rs->node, NULL, "style");
    }
    memset(&changes[n], 0, sizeof changes[n]);
    changes[n].node = rs->node;
    changes[n].reasons = GLAY_CHANGE_STYLE;
  }
  size_t count = declared->restyle_count;
  for (size_t n = 0; n < n_choices; n++) {
    const GLAY_PositionChoice * c = &declared->choices[n];
    const char * pseudo = c->pseudo == GLAY_PSEUDO_BEFORE ? "::before" : c->pseudo == GLAY_PSEUDO_AFTER ? "::after" : NULL;
    if (c->pseudo != GLAY_PSEUDO_NONE && !pseudo) {
      die("a position option of a pseudo-element the driver does not name", file);
    }
    if (gmark_cssom_document_set_position_option(doc, c->element, pseudo, pseudo ? strlen(pseudo) : 0,
            back || c->option == GLAY_POSITION_OPTION_NONE ? GMARK_CSS_POSITION_OPTION_NONE : c->option,
            &c->containing_flow) != GMARK_CSS_OK) {
      die("a position option could not be recorded", file);
    }
    memset(&changes[count], 0, sizeof changes[count]);
    changes[count].node = c->element;
    changes[count++].reasons = GLAY_CHANGE_STYLE;
  }
  memset(&error, 0, sizeof error);
  if (gmark_cssom_markup_sync(binding, NULL) != GMARK_CSS_OK ||
      glay_context_changed(context, changes, count, &error) != GLAY_OK) {
    die("the restyle was not told to layout", file);
  }
  free(changes);
}

/* ---- the boxes a layout made: every box with a node, at its border box in the initial containing block ---- */

typedef struct Placed {
  const GLAY_Fragment * f;
  const void * node;
  const void * parent; /* the node of the nearest fragment above it with a box that has one; NULL for none */
  bool in_line;        /* a fragment of an inline box (its parent fragment is a line's, which has no box) */
  bool out_of_flow;    /* an absolutely or fixed positioned box, or a float */
  bool lifted;         /* laid out by a box further up than its parent, as one that spans columns is */
  bool pseudo;         /* a ::before's or an ::after's box, `node` its element: no element is measured by it, but see counts_toward() */
  int32_t x, y, w, h;
  int32_t lx, ly, lw, lh; /* as laid out, before any transform: what CSSOM View's offset and client values read */
} Placed;

typedef struct Placements {
  Placed * items;
  size_t count, cap;
} Placements;

/* A 4x4 matrix, column-major as GLAY_FragmentTransform is. */
typedef struct Matrix {
  double m[16];
} Matrix;

static Matrix identity(void) {
  Matrix o;
  memset(&o, 0, sizeof o);
  o.m[0] = o.m[5] = o.m[10] = o.m[15] = 1.0;
  return o;
}

static Matrix multiply(const Matrix * a, const double b[16]) {
  Matrix o;
  for (int c = 0; c < 4; c++) {
    for (int r = 0; r < 4; r++) {
      double s = 0;
      for (int k = 0; k < 4; k++) {
        s += a->m[k * 4 + r] * b[c * 4 + k];
      }
      o.m[c * 4 + r] = s;
    }
  }
  return o;
}

/* CSS Transforms 2, 6: a flat element's accumulated matrix, as its children take it: its z row and column dropped. */
static Matrix flatten(Matrix a) {
  a.m[2] = a.m[6] = a.m[14] = 0;
  a.m[8] = a.m[9] = a.m[11] = 0;
  a.m[10] = 1;
  return a;
}

/* A coordinate in px to 1/64 px, outward: `up` for an end. A browser's rectangle is a float one; a corpus case puts an
   `id` only on a box whose mapped corners fall on whole layout units, so this rounds nothing there. */
static int32_t outward(double px, bool up) {
  double raw = gmath_round(px * 1048576.0) / 1048576.0 * 64.0;
  raw = up ? gmath_ceil(raw) : gmath_floor(raw);
  if (!(raw > -2147483648.0) || !(raw < 2147483647.0)) {
    die("a transformed box lies outside the layout unit's range", NULL);
  }
  return (int32_t)raw;
}

/* The box `w` by `h` (1/64 px) at the origin of the coordinates `m` maps to the initial containing block's. */
static void map_box(const Matrix * m, int32_t w, int32_t h, Placed * out) {
  double xs[2] = {0, w / 64.0}, ys[2] = {0, h / 64.0};
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  for (int i = 0; i < 4; i++) {
    double x = xs[i & 1], y = ys[i >> 1];
    double px = m->m[0] * x + m->m[4] * y + m->m[12];
    double py = m->m[1] * x + m->m[5] * y + m->m[13];
    double pw = m->m[3] * x + m->m[7] * y + m->m[15];
    if (!(pw > 0)) {
      die("a corpus box lies behind the viewer", NULL);
    }
    px /= pw;
    py /= pw;
    if (i == 0 || px < x0) {
      x0 = px;
    }
    if (i == 0 || py < y0) {
      y0 = py;
    }
    if (i == 0 || px > x1) {
      x1 = px;
    }
    if (i == 0 || py > y1) {
      y1 = py;
    }
  }
  out->x = outward(x0, false);
  out->y = outward(y0, false);
  out->w = outward(x1, true) - out->x;
  out->h = outward(y1, true) - out->y;
}

static void shifts_put(const GLAY_StickyShift * s, size_t count, Shifts * out) {
  for (size_t k = 0; k < count; k++) {
    if (out->count == out->cap) {
      out->cap = out->cap ? out->cap * 2 : 16;
      out->items = (Shift *)xrealloc(out->items, sizeof *out->items * out->cap);
    }
    out->items[out->count].fragment = s[k].fragment;
    out->items[out->count].x = glay_unit_to_raw(s[k].x);
    out->items[out->count].y = glay_unit_to_raw(s[k].y);
    out->count++;
  }
}

/* Adds what a page itself shifts. */
static void page_shifts_of(const GLAY_LayoutResult * page, Shifts * out) {
  GLAY_StickyShift * s;
  GLAY_Error error;
  size_t count = 0;
  memset(&error, 0, sizeof error);
  if (glay_page_sticky_shifts(page, NULL, 0, &count, &error) != GLAY_OK) {
    die("a page's sticky shifts failed", error.message);
  }
  if (!count) {
    return;
  }
  s = (GLAY_StickyShift *)xrealloc(NULL, sizeof *s * count);
  if (glay_page_sticky_shifts(page, s, count, &count, &error) != GLAY_OK) {
    die("a page's sticky shifts failed", error.message);
  }
  shifts_put(s, count, out);
  free(s);
}

/* Each child's logical rectangle turned into a physical one in its parent's, and offset by the parent's position.
   Placements are in tree order (a parent before its children, children in their order), so that an element's first is
   the one on its first line. Iterative: a fragment tree is as deep as the document, and the limits allow more depth than
   a C stack. */
/* Adds what the scroll container `f`, scrolled (x, y) physical 1/64 px, shifts below it. */
static void shifts_of(const GLAY_Fragment * f, int32_t x, int32_t y, Shifts * out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  bool horizontal = glay_flow_inline_is_horizontal(flow);
  GMARK_CSS_Side inline_end = gmark_css_flow_inline_side(flow, true), block_end = gmark_css_flow_block_side(flow, true);
  GLAY_ScrollState at;
  GLAY_StickyShift * s;
  GLAY_Error error;
  size_t count = 0;
  int32_t i = horizontal ? x : y, b = horizontal ? y : x;
  bool clamped = false;
  memset(&at, 0, sizeof at);
  memset(&error, 0, sizeof error);
  at.size = sizeof at;
  at.inline_offset = glay_unit_from_raw(inline_end == GMARK_CSS_SIDE_LEFT || inline_end == GMARK_CSS_SIDE_TOP ? -i : i, &clamped);
  at.block_offset = glay_unit_from_raw(block_end == GMARK_CSS_SIDE_LEFT || block_end == GMARK_CSS_SIDE_TOP ? -b : b, &clamped);
  if (glay_fragment_sticky_shifts(f, &at, NULL, 0, &count, &error) != GLAY_OK) {
    die("sticky shifts failed", error.message);
  }
  if (!count) {
    return;
  }
  s = (GLAY_StickyShift *)xrealloc(NULL, sizeof *s * count);
  if (glay_fragment_sticky_shifts(f, &at, s, count, &count, &error) != GLAY_OK) {
    die("sticky shifts failed", error.message);
  }
  shifts_put(s, count, out);
  free(s);
}

static bool anchor_scroll(void * user, const void * element, int pseudo, const void * anchor, int anchor_pseudo,
    GLAY_Unit * x, GLAY_Unit * y) {
  const Declared * d = (const Declared *)user;
  for (size_t i = 0; i < d->remembered_count; i++) {
    const GLAY_RememberedScroll * r = &d->remembered[i];
    if (r->element == element && r->pseudo == pseudo && r->anchor == anchor && r->anchor_pseudo == anchor_pseudo) {
      *x = r->x;
      *y = r->y;
      return true;
    }
  }
  return false;
}

/* Keep what the layout just made remembered, in place of what was kept. */
static void remember_scrolls(const GLAY_Context * context, Declared * d) {
  size_t n = 0;
  const GLAY_RememberedScroll * list = glay_context_remembered_scrolls(context, &n);
  d->remembered = (GLAY_RememberedScroll *)xrealloc(d->remembered, sizeof *list * (n + 1));
  if (n) {
    memcpy(d->remembered, list, sizeof *list * n);
  }
  d->remembered_count = n;
}

/* What each node's chain moves its content by, worked out once: an anchor node's chain holds two others, so walking
   them again from each is exponential in how deep anchored boxes are anchored to one another. */
typedef struct Moved {
  int32_t x, y;
  bool known;
} Moved;

/* How far scrolling, sticky positioning and anchors move what is drawn through the chain of `node`, in 1/64 px. */
static Moved moved_by(const GLAY_PaintList * list, size_t node, const Declared * d, const Shifts * sticky, Moved * memo) {
  Moved m = {0, 0, true};
  if (!node) {
    return m;
  }
  if (memo[node].known) {
    return memo[node];
  }
  const GLAY_PaintNode * k = glay_paint_list_node(list, node);
  Moved up = moved_by(list, k->parent, d, sticky, memo);
  m.x = up.x;
  m.y = up.y;
  if (k->kind == GLAY_PAINT_NODE_SCROLL) {
    for (size_t s = 0; s < d->scroll_count; s++) {
      if (d->scrolls[s].fragment == k->fragment) {
        m.x -= (int32_t)d->scrolls[s].x;
        m.y -= (int32_t)d->scrolls[s].y;
      }
    }
  }
  else if (k->kind == GLAY_PAINT_NODE_STICKY) {
    for (size_t s = 0; s < sticky->count; s++) {
      if (sticky->items[s].fragment == k->fragment) {
        m.x += sticky->items[s].x;
        m.y += sticky->items[s].y;
      }
    }
  }
  else if (k->kind == GLAY_PAINT_NODE_ANCHOR) {
    /* The default scroll shift (GLAY_PAINT_NODE_ANCHOR). */
    Moved a = moved_by(list, k->anchor, d, sticky, memo);
    m.x += k->clip_x ? a.x - up.x + glay_unit_to_raw(k->remembered_x) : 0;
    m.y += k->clip_y ? a.y - up.y + glay_unit_to_raw(k->remembered_y) : 0;
  }
  memo[node] = m;
  return m;
}

/* The shifts of the anchor-positioned boxes of the layout just made, scrolled as the case declares. */
static void anchor_shifts(const GLAY_Context * context, const GLAY_LayoutResult * result, Declared * d) {
  GLAY_PaintList * list = NULL;
  Shifts sticky = {NULL, 0, 0};
  GLAY_Error error;
  memset(&error, 0, sizeof error);
  d->anchors.count = 0;
  if (glay_context_paint_list(context, result, &list, &error) != GLAY_OK) {
    die("the paint order failed", error.message);
  }
  for (size_t i = 0; i < glay_paint_list_node_count(list); i++) {
    const GLAY_PaintNode * k = glay_paint_list_node(list, i);
    if (k->kind == GLAY_PAINT_NODE_SCROLL) {
      int32_t x = 0, y = 0;
      for (size_t s = 0; s < d->scroll_count; s++) {
        if (d->scrolls[s].fragment == k->fragment) {
          x = (int32_t)d->scrolls[s].x;
          y = (int32_t)d->scrolls[s].y;
        }
      }
      shifts_of(k->fragment, x, y, &sticky);
    }
  }
  Moved * memo = (Moved *)xrealloc(NULL, sizeof *memo * (glay_paint_list_node_count(list) + 1));
  memset(memo, 0, sizeof *memo * (glay_paint_list_node_count(list) + 1));
  for (size_t i = 0; i < glay_paint_list_node_count(list); i++) {
    const GLAY_PaintNode * k = glay_paint_list_node(list, i);
    if (k->kind == GLAY_PAINT_NODE_ANCHOR) {
      Moved own = moved_by(list, i, d, &sticky, memo), up = moved_by(list, k->parent, d, &sticky, memo);
      Shift s = {k->fragment, own.x - up.x, own.y - up.y};
      if (d->anchors.count == d->anchors.cap) {
        d->anchors.cap = d->anchors.cap ? d->anchors.cap * 2 : 16;
        d->anchors.items = (Shift *)xrealloc(d->anchors.items, sizeof *d->anchors.items * d->anchors.cap);
      }
      d->anchors.items[d->anchors.count++] = s;
    }
  }
  free(memo);
  free(sticky.items);
  glay_paint_list_destroy(list);
}

static void place_all(const GLAY_LayoutResult * page, const GLAY_Fragment * root, const Declared * declared, Placements * out) {
  Shifts shifts = {NULL, 0, 0};
  typedef struct Frame {
    const GLAY_Fragment * f;
    const void * node; /* the node of the nearest fragment at or above f whose box has one */
    int32_t x, y;
    bool mapped; /* under a transform: `m` maps f's own coordinates (px) to the initial containing block's */
    Matrix m;
    bool placed; /* f is an element's: `item` is its placement */
    Placed item;
  } Frame;
  Frame * stack = NULL;
  size_t depth = 0, cap = 0;
  stack = (Frame *)xrealloc(stack, sizeof *stack * (cap = 64));
  if (page) {
    page_shifts_of(page, &shifts);
  }
  stack[depth++] = (Frame){root, NULL, 0, 0, false, identity(), false, {0}};
  while (depth) {
    Frame fr = stack[--depth];
    if (fr.placed) {
      if (out->count == out->cap) {
        out->cap = out->cap ? out->cap * 2 : 64;
        out->items = (Placed *)xrealloc(out->items, sizeof *out->items * out->cap);
      }
      out->items[out->count++] = fr.item;
    }
    const GMARK_CSS_Flow * flow = glay_fragment_flow(fr.f);
    GLAY_LogicalSize own = glay_fragment_size(fr.f);
    bool horizontal = glay_flow_inline_is_horizontal(flow);
    GLAY_Unit pw = horizontal ? own.inline_size : own.block_size;
    GLAY_Unit ph = horizontal ? own.block_size : own.inline_size;
    size_t n = glay_fragment_child_count(fr.f);
    /* A scrolled scroll container's contents are painted its scroll position back (AL-15: layout places them as at the
       initial position). */
    int32_t scroll_x = 0, scroll_y = 0;
    for (size_t s = 0; s < declared->scroll_count; s++) {
      if (declared->scrolls[s].fragment == fr.f) {
        scroll_x = (int32_t)declared->scrolls[s].x;
        scroll_y = (int32_t)declared->scrolls[s].y;
      }
    }
    shifts_of(fr.f, scroll_x, scroll_y, &shifts);
    for (size_t i = n; i-- > 0;) {
      const GLAY_Fragment * k = glay_fragment_child(fr.f, i);
      GLAY_LogicalRect lr;
      GLAY_PhysicalRect pr;
      bool clamped = false;
      const GLAY_Box * b;
      int32_t x, y;
      bool mapped;
      Matrix m = identity();
      memset(&lr, 0, sizeof lr);
      memset(&pr, 0, sizeof pr);
      lr.offset = glay_fragment_child_offset(fr.f, i);
      lr.size = glay_fragment_size_in(k, flow);
      if (glay_logical_to_physical(flow, pw, ph, &lr, &pr, &clamped) != GLAY_OK) {
        die("a fragment's rectangle does not map to physical", NULL);
      }
      /* How far it is painted back: by the scroll, less its sticky shift; a box fixed to the viewport not at all, nor a
         scrolling fieldset's legend. */
      int32_t back_x = scroll_x, back_y = scroll_y;
      if (glay_fragment_child_fixed(fr.f, i) || glay_fragment_child_unscrolled(fr.f, i)) {
        back_x = 0;
        back_y = 0;
      }
      for (size_t s = 0; s < shifts.count; s++) {
        if (shifts.items[s].fragment == k) {
          back_x -= shifts.items[s].x;
          back_y -= shifts.items[s].y;
        }
      }
      for (size_t s = 0; s < declared->anchors.count; s++) {
        if (declared->anchors.items[s].fragment == k) {
          back_x -= declared->anchors.items[s].x;
          back_y -= declared->anchors.items[s].y;
        }
      }
      x = fr.x + glay_unit_to_raw(pr.x) - back_x;
      y = fr.y + glay_unit_to_raw(pr.y) - back_y;
      b = glay_fragment_box(k);
      {
        const GLAY_FragmentTransform * t = glay_fragment_transform(k);
        const GLAY_FragmentTransform * persp = glay_fragment_perspective(fr.f);
        mapped = fr.mapped || t;
        if (mapped) {
          /* The parent's accumulated matrix, its perspective, the child's place in it, and the child's transform. */
          Matrix base = fr.mapped ? fr.m : identity(), at = identity();
          if (!fr.mapped) {
            base.m[12] = fr.x / 64.0;
            base.m[13] = fr.y / 64.0;
          }
          if (persp && t) {
            base = multiply(&base, persp->m);
          }
          at.m[12] = (glay_unit_to_raw(pr.x) - back_x) / 64.0;
          at.m[13] = (glay_unit_to_raw(pr.y) - back_y) / 64.0;
          m = multiply(&base, at.m);
          if (t) {
            m = multiply(&m, t->m);
          }
          m = flatten(m);
        }
      }
      if (depth == cap) {
        stack = (Frame *)xrealloc(stack, sizeof *stack * (cap *= 2));
      }
      stack[depth] = (Frame){k, b && glay_box_node(b) ? glay_box_node(b) : fr.node, x, y, mapped, m, false, {0}};
      const GLAY_Pseudo pseudo = b ? glay_box_pseudo(b) : GLAY_PSEUDO_NONE;
      /* (The other pseudo-elements are beside their element, not in it, or are of no block in it.) */
      if (b && glay_box_node(b) && (pseudo == GLAY_PSEUDO_NONE || pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_AFTER)) {
        stack[depth].placed = true;
        stack[depth].item = (Placed){k, glay_box_node(b), fr.node, glay_fragment_box(fr.f) == NULL, false,
            glay_fragment_box(fr.f) != glay_box_parent(b),
            pseudo != GLAY_PSEUDO_NONE, x, y,
            glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height), x, y, glay_unit_to_raw(pr.width),
            glay_unit_to_raw(pr.height)};
        const GMARK_CSS_Value * at = gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay_box_style(b),
            declared->position_property);
        const GMARK_CSS_Value * floats = gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay_box_style(b),
            declared->float_property);
        stack[depth].item.out_of_flow = (floats && floats->kind == GMARK_CSS_VAL_KEYWORD &&
            !(floats->text.length == 4 && !strncmp(floats->text.data, "none", 4))) || (at && at->kind == GMARK_CSS_VAL_KEYWORD &&
            ((at->text.length == 8 && !strncmp(at->text.data, "absolute", 8)) ||
                (at->text.length == 5 && !strncmp(at->text.data, "fixed", 5))));
        if (mapped) {
          map_box(&m, glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height), &stack[depth].item);
        }
      }
      depth++;
    }
  }
  free(stack);
}

/* Whether `n` is inside an svg element: it has no CSS box, and the corpus does not measure it. */
static bool in_svg(const GMARK_Tree_Node * n) {
  const GMARK_Tree_Node * p = gmark_tree_node_parent(n);
  const char * ns = p && gmark_tree_node_kind(p) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_namespace(p) : NULL;
  return ns && strcmp(ns, "http://www.w3.org/2000/svg") == 0;
}

/* Whether `n` is `e` or below it in the document. */
static bool within(const GMARK_Tree_Node * n, const GMARK_Tree_Node * e) {
  for (; n; n = gmark_tree_node_parent(n)) {
    if (n == e) {
      return true;
    }
  }
  return false;
}

/* Whether placement `p` counts toward element `e`'s rectangle: one of its own fragments, or, for an element with an
   inline box, a box that the inline box was split around (CSS 2 §9.2.1.1), generated by a descendant or by the
   ::before or ::after of it or of one: a fragment whose parent fragment is not `e`'s or a descendant's. Both pinned browsers'
   getBoundingClientRect() covers such a block (Chromium lays it out inside the inline box, Firefox makes it a
   continuation of it); in layout's box tree it is the block container's child, a sibling of the inline box's parts. A
   fragment on a line (a descendant's inline box, or an atomic inline the inline box holds) is not one:
   getBoundingClientRect() unions only the element's own boxes there, and an inline-block taller than the inline box's
   content area sticks out of it. */
static bool counts_toward(const Placements * placed, const Placed * p, const GMARK_Tree_Node * e) {
  /* An empty box above where an element begins, for a positioned box that goes back past it, is no fragment of the element's. */
  if (glay_fragment_part(p->f) == GLAY_FRAGMENT_AHEAD) {
    return false;
  }
  bool split = false;
  if (p->node == (const void *)e && !p->pseudo) {
    return true;
  }
  if (p->in_line || p->out_of_flow || p->lifted) {
    return false;
  }
  if (!within((const GMARK_Tree_Node *)p->node, e) || within((const GMARK_Tree_Node *)p->parent, e)) {
    return false;
  }
  for (size_t i = 0; i < placed->count && !split; i++) {
    split = placed->items[i].node == (const void *)e && !placed->items[i].pseudo && placed->items[i].in_line;
  }
  return split;
}

/* ---- refusals ---- */

typedef struct Refusals {
  char * text; /* "feature (step); feature (step)", each distinct one once, in the order first reported */
  size_t len, cap;
} Refusals;

static void refused(void * user, const GLAY_Refusal * r) {
  Refusals * rs = (Refusals *)user;
  char one[512];
  int n = snprintf(one, sizeof one, "%s (%s)", r->feature, r->step);
  if (n < 0 || (size_t)n >= sizeof one) {
    die("a refusal's name is too long", r->feature);
  }
  /* Distinct: the same feature on many elements is one reason the case is refused. */
  for (size_t at = 0; rs->text && at < rs->len;) {
    const char * end = strstr(rs->text + at, "; ");
    size_t piece = end ? (size_t)(end - (rs->text + at)) : rs->len - at;
    if (piece == (size_t)n && memcmp(rs->text + at, one, piece) == 0) {
      return;
    }
    at += piece + 2;
  }
  if (rs->len + (size_t)n + 3 > rs->cap) {
    rs->cap = (rs->len + (size_t)n + 3) * 2;
    rs->text = (char *)xrealloc(rs->text, rs->cap);
  }
  if (rs->len) {
    memcpy(rs->text + rs->len, "; ", 2);
    rs->len += 2;
  }
  memcpy(rs->text + rs->len, one, (size_t)n);
  rs->len += (size_t)n;
  rs->text[rs->len] = '\0';
}

/* ---- the images: what a browser's decoder reports of the files images.py writes ---- */

static const char * g_images; /* IMAGES_DIR */

static uint32_t be32(const unsigned char * p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint16_t be16(const unsigned char * p) {
  return (uint16_t)(p[0] << 8 | p[1]);
}

/* An SVG root attribute's value as a number of px (a bare number or one followed by `px`), false when it is absent. */
static bool svg_number(const char * svg, const char * name, double * out) {
  char key[32];
  const char * at;
  char * end = NULL;
  snprintf(key, sizeof key, " %s=\"", name);
  if (!(at = strstr(svg, key))) {
    return false;
  }
  *out = strtod(at + strlen(key), &end);
  return end && (*end == '"' || strncmp(end, "px\"", 3) == 0);
}

/* The file a URL of a test names: `/x` under the checkout's root, `x` beside the page. False for a URL with a scheme. */
static bool wpt_path(const char * url, size_t length, char * out, size_t size) {
  const char * end = url + length;
  for (const char * p = url; p < end; p++) {
    if (*p == ':') {
      return false;
    }
    if (*p == '?' || *p == '#') {
      end = p;
    }
  }
  length = (size_t)(end - url);
  return length && length < size &&
      snprintf(out, size, "%s/%.*s", url[0] == '/' ? g_wpt_root : g_wpt_dir, (int)length, url) < (int)size;
}

/* The text of a `<link rel=stylesheet>` of a test. The sheet copies it before the next call. */
static GMARK_CSS_Status wpt_link(void * user, const GMARK_CSSOM_Link_Request * request, GMARK_CSSOM_Link_Text * text,
    GMARK_CSSOM_Link_Outcome * outcome) {
  static char * data;
  char path[8192];
  size_t length = 0;
  FILE * f;
  (void)user;
  *outcome = GMARK_CSSOM_LINK_FAILED;
  if (request->alternate || request->disabled || !wpt_path(request->href, request->href_length, path, sizeof path) ||
      !(f = fopen(path, "rb"))) {
    return GMARK_CSS_OK;
  }
  fclose(f);
  free(data);
  data = read_file(path, &length);
  text->text = data;
  text->length = length;
  text->origin_clean = true;
  *outcome = GMARK_CSSOM_LINK_LOADED;
  return GMARK_CSS_OK;
}

/* The measurement of /images/<name>, false when it is not one of the images or cannot be read (failed to load). */
static bool measure_image(const char * url, size_t url_len, GLAY_Replaced * out) {
  static const char prefix[] = "/images/";
  char path[8192];
  size_t len = 0, n = sizeof prefix - 1;
  unsigned char * data;
  bool ok = false, clamped = false;
  FILE * f;
  if (g_wpt_root) {
    if (!wpt_path(url, url_len, path, sizeof path)) {
      return false;
    }
  }
  else {
    if (url_len <= n || memcmp(url, prefix, n) != 0 || url_len - n > 200 || memchr(url + n, '/', url_len - n)) {
      return false;
    }
    snprintf(path, sizeof path, "%s/%.*s", g_images, (int)(url_len - n), url + n);
  }
  if (!(f = fopen(path, "rb"))) {
    return false;
  }
  fclose(f);
  data = (unsigned char *)read_file(path, &len);
  memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  out->version = 1;
  if (len >= 24 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0 && memcmp(data + 12, "IHDR", 4) == 0) {
    uint32_t w = be32(data + 16), h = be32(data + 20);
    out->has_natural_width = out->has_natural_height = true;
    out->natural_width = glay_unit_from_px_int((int32_t)w, &clamped);
    out->natural_height = glay_unit_from_px_int((int32_t)h, &clamped);
    out->has_natural_ratio = w > 0 && h > 0;
    out->ratio_width = w;
    out->ratio_height = h;
    out->raster = true;
    ok = w > 0 && h > 0;
  } else if (len >= 4 && data[0] == 0xFF && data[1] == 0xD8) {
    /* The segments up to the frame: APP1's EXIF orientation (a big-endian TIFF, IFD0's 0x0112), SOF0's size. */
    size_t i = 2;
    unsigned orientation = 1;
    while (i + 4 <= len && data[i] == 0xFF) {
      unsigned marker = data[i + 1];
      size_t seg = be16(data + i + 2);
      const unsigned char * p = data + i + 4;
      if (i + 2 + seg > len || seg < 2) {
        break;
      }
      if (marker == 0xE1 && seg >= 2 + 6 + 8 + 2 + 12 && memcmp(p, "Exif\0\0MM", 8) == 0) {
        const unsigned char * tiff = p + 6;
        uint32_t ifd = be32(tiff + 4);
        if (6 + ifd + 2 <= seg - 2) {
          unsigned count = be16(tiff + ifd);
          for (unsigned k = 0; k < count && 6 + ifd + 2 + 12 * (k + 1) <= seg - 2; k++) {
            const unsigned char * entry = tiff + ifd + 2 + 12 * k;
            if (be16(entry) == 0x0112 && be16(entry + 2) == 3) {
              orientation = be16(entry + 8);
            }
          }
        }
      } else if (marker == 0xC0 && seg >= 2 + 5) {
        uint32_t h = be16(p + 1), w = be16(p + 3);
        out->has_natural_width = out->has_natural_height = true;
        out->natural_width = glay_unit_from_px_int((int32_t)w, &clamped);
        out->natural_height = glay_unit_from_px_int((int32_t)h, &clamped);
        out->has_natural_ratio = w > 0 && h > 0;
        out->ratio_width = w;
        out->ratio_height = h;
        out->raster = true;
        out->orientation_swaps = orientation >= 5 && orientation <= 8;
        ok = w > 0 && h > 0;
        break;
      }
      i += 2 + seg;
    }
  } else if (len >= 5 && (memcmp(data, "<svg ", 5) == 0 || (g_wpt_root && (memcmp(data, "<?xml", 5) == 0 || memcmp(data, "<!--", 4) == 0)))) {
    /* The root element's start tag only. */
    char * svg = (char *)xrealloc(NULL, len + 1);
    char * close, * start;
    double w = 0, h = 0, vb[4];
    bool has_w, has_h;
    memcpy(svg, data, len);
    svg[len] = '\0';
    /* A web-platform-tests file may put an XML declaration or a comment before the root element. */
    if ((start = strstr(svg, "<svg")) && start != svg) {
      memmove(svg, start, strlen(start) + 1);
    }
    if (strncmp(svg, "<svg", 4) == 0 && (close = strchr(svg, '>'))) {
      const char * vbox;
      *close = '\0';
      has_w = svg_number(svg, "width", &w) && w >= 0;
      has_h = svg_number(svg, "height", &h) && h >= 0;
      out->has_natural_width = has_w;
      out->has_natural_height = has_h;
      out->natural_width = glay_unit_from_px_int((int32_t)w, &clamped);
      out->natural_height = glay_unit_from_px_int((int32_t)h, &clamped);
      if (has_w && has_h && w > 0 && h > 0) {
        out->has_natural_ratio = true;
        out->ratio_width = w;
        out->ratio_height = h;
      } else if ((vbox = strstr(svg, " viewBox=\"")) &&
                 sscanf(vbox + 10, "%lf %lf %lf %lf", &vb[0], &vb[1], &vb[2], &vb[3]) == 4 && vb[2] > 0 && vb[3] > 0) {
        out->has_natural_ratio = true;
        out->ratio_width = vb[2];
        out->ratio_height = vb[3];
      }
      ok = true;
    }
    free(svg);
  }
  free(data);
  return ok && !clamped;
}

/* An attribute that is a number of px (a bare number or one followed by `px`), false otherwise. */
static bool px_attribute(const GMARK_Tree_Node * element, const char * name, double * out) {
  GMARK_Tree_Attribute a;
  char * end = NULL;
  if (!gmark_tree_element_get_attribute(element, NULL, name, &a) || !a.value_length) {
    return false;
  }
  *out = strtod(a.value, &end);
  return end && end != a.value && (*end == '\0' || strcmp(end, "px") == 0) && *out >= 0 && *out <= 1000000;
}

/* A web-platform-tests page's elements that are replaced whatever they load, which this program loads nothing of: an
   `iframe` and an `embed`, of no natural size (HTML, "Embedded content"), and an outermost `svg`, whose natural size is its
   `width` and `height` and whose ratio theirs or else its `viewBox`'s (SVG 2, "Intrinsic sizing properties"). */
static bool replaced_unloaded(const GMARK_Tree_Node * element, const char * ns, GLAY_Replaced * m) {
  const char * name = gmark_tree_element_local_name(element);
  GMARK_Tree_Node * parent;
  GMARK_Tree_Attribute box;
  double w = 0, h = 0, vb[4];
  bool has_w, has_h, clamped = false;
  memset(m, 0, sizeof *m);
  m->version = 1;
  if (strcmp(ns, GMARK_TREE_NS_HTML) == 0) {
    return strcmp(name, "iframe") == 0 || strcmp(name, "embed") == 0;
  }
  parent = gmark_tree_node_parent(element);
  if (strcmp(ns, GMARK_TREE_NS_SVG) != 0 || strcmp(name, "svg") != 0 ||
      (parent && gmark_tree_element_namespace(parent) && strcmp(gmark_tree_element_namespace(parent), GMARK_TREE_NS_SVG) == 0)) {
    return false;
  }
  has_w = px_attribute(element, "width", &w);
  has_h = px_attribute(element, "height", &h);
  m->has_natural_width = has_w;
  m->has_natural_height = has_h;
  m->natural_width = glay_unit_from_px_int((int32_t)w, &clamped);
  m->natural_height = glay_unit_from_px_int((int32_t)h, &clamped);
  if (has_w && has_h && w > 0 && h > 0) {
    m->has_natural_ratio = true;
    m->ratio_width = w;
    m->ratio_height = h;
  }
  else if (gmark_tree_element_get_attribute(element, NULL, "viewBox", &box) &&
           sscanf(box.value, "%lf %lf %lf %lf", &vb[0], &vb[1], &vb[2], &vb[3]) == 4 && vb[2] > 0 && vb[3] > 0) {
    m->has_natural_ratio = true;
    m->ratio_width = vb[2];
    m->ratio_height = vb[3];
  }
  return true;
}

/* The styled tree's `replaced`: an HTML img whose src is one of the images. */
static GLAY_Result caller_replaced(void * user, const GMARK_Tree_Node * element, bool * is_replaced, GLAY_Replaced * out,
    GLAY_Error * error) {
  GMARK_Tree_Attribute src;
  const char * ns = gmark_tree_element_namespace(element);
  GLAY_Replaced m;
  (void)user;
  (void)error;
  *is_replaced = false;
  if (g_wpt_root && ns && strcmp(ns, GMARK_TREE_NS_HTML) == 0 && strcmp(gmark_tree_element_local_name(element), "canvas") == 0) {
    /* HTML, "The canvas element": its natural size is its bitmap's, the `width` and `height` attributes, 300 by 150
       without them. */
    bool clamped = false;
    long w = 300, h = 150;
    GMARK_Tree_Attribute a;
    if (gmark_tree_element_get_attribute(element, NULL, "width", &a)) {
      w = strtol(a.value, NULL, 10);
    }
    if (gmark_tree_element_get_attribute(element, NULL, "height", &a)) {
      h = strtol(a.value, NULL, 10);
    }
    if (w < 0 || h < 0 || w > 1000000 || h > 1000000) {
      return GLAY_OK;
    }
    memset(&m, 0, sizeof m);
    m.version = 1;
    m.has_natural_width = m.has_natural_height = true;
    m.natural_width = glay_unit_from_px_int((int32_t)w, &clamped);
    m.natural_height = glay_unit_from_px_int((int32_t)h, &clamped);
    m.has_natural_ratio = w > 0 && h > 0;
    m.ratio_width = (double)w;
    m.ratio_height = (double)h;
    m.raster = true;
    m.size = out->size < sizeof m ? out->size : sizeof m;
    memcpy(out, &m, m.size);
    *is_replaced = true;
    return GLAY_OK;
  }
  if (g_wpt_root && ns && strcmp(ns, GMARK_TREE_NS_HTML) == 0 && strcmp(gmark_tree_element_local_name(element), "video") == 0 &&
      !gmark_tree_element_get_attribute(element, NULL, "src", &src) &&
      !gmark_tree_element_get_attribute(element, NULL, "poster", &src) && !gmark_tree_node_first_child(element)) {
    /* HTML, "The video element": with neither a resource nor a poster frame it has no natural size and no ratio. */
    memset(&m, 0, sizeof m);
    m.version = 1;
    m.size = out->size < sizeof m ? out->size : sizeof m;
    memcpy(out, &m, m.size);
    *is_replaced = true;
    return GLAY_OK;
  }
  if (g_wpt_root && ns && replaced_unloaded(element, ns, &m)) {
    m.size = out->size < sizeof m ? out->size : sizeof m;
    memcpy(out, &m, m.size);
    *is_replaced = true;
    return GLAY_OK;
  }
  if (g_wpt_root && ns && strcmp(ns, GMARK_TREE_NS_HTML) == 0 && strcmp(gmark_tree_element_local_name(element), "img") == 0 &&
      (!gmark_tree_element_get_attribute(element, NULL, "src", &src) || !src.value_length)) {
    GMARK_Tree_Attribute alt;
    if (!gmark_tree_element_get_attribute(element, NULL, "alt", &alt) || !alt.value_length) {
      /* HTML, "Images": an img that represents nothing is a replaced element whose natural dimensions are 0. One with
         alternative text is not: it is its text, which this program does not set. */
      memset(&m, 0, sizeof m);
      m.version = 1;
      m.size = out->size < sizeof m ? out->size : sizeof m;
      m.has_natural_width = m.has_natural_height = true;
      memcpy(out, &m, m.size);
      *is_replaced = true;
    }
    return GLAY_OK;
  }
  if (!ns || strcmp(ns, GMARK_TREE_NS_HTML) != 0 || strcmp(gmark_tree_element_local_name(element), "img") != 0 ||
      !gmark_tree_element_get_attribute(element, NULL, "src", &src) || !measure_image(src.value, src.value_length, &m)) {
    return GLAY_OK;
  }
  m.size = out->size < sizeof m ? out->size : sizeof m;
  memcpy(out, &m, m.size);
  *is_replaced = true;
  return GLAY_OK;
}

/* The styled tree's `image`: a url() of one of the images; an image function has no natural size. */
static GLAY_Result caller_image(void * user, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image,
    bool * valid, GLAY_Replaced * out, GLAY_Error * error) {
  GLAY_Replaced m;
  size_t size = out->size;
  (void)user;
  (void)element;
  (void)pseudo;
  (void)error;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  if (image->kind == GMARK_CSS_VAL_URL) {
    *valid = image->text.data && measure_image(image->text.data, image->text.length, &m);
  } else {
    *valid = true;
  }
  m.size = size < sizeof m ? size : sizeof m;
  memcpy(out, &m, m.size);
  return GLAY_OK;
}

/* The alpha of the last image asked for, `g_alpha_size` bytes of room. */
static uint8_t * g_alpha;
static size_t g_alpha_size;

/* The bytes of base64 text, in place of `*out`; their number, or 0 where it is not that. */
static size_t base64_bytes(const char * text, size_t n, unsigned char * out) {
  uint32_t bits = 0;
  size_t made = 0;
  int have = 0;
  while (n && text[n - 1] == '=') {
    n--;
  }
  for (size_t i = 0; i < n; i++) {
    char c = text[i];
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
        : c == '+'               ? 62
        : c == '/'               ? 63
                                 : -1;
    if (v < 0) {
      return 0;
    }
    bits = bits << 6 | (uint32_t)v;
    if ((have += 6) >= 8) {
      have -= 8;
      out[made++] = (unsigned char)(bits >> have);
    }
  }
  return made;
}

/* The rows of an 8-bit RGBA PNG whose one IDAT is stored, not compressed, and whose rows have no filter: what the cases'
   own images are. Each row is a filter byte and its pixels; they are moved together over the blocks' headers. */
static bool stored_png(unsigned char * d, size_t len, uint32_t * w, uint32_t * h, const unsigned char ** rows) {
  size_t at, end, n = 0, size;
  unsigned char * to;
  bool last = false;
  if (len < 33 + 12 || memcmp(d, "\x89PNG\r\n\x1a\n", 8) != 0 || memcmp(d + 12, "IHDR", 4) != 0 || d[24] != 8 || d[25] != 6 || d[28] != 0 ||
      memcmp(d + 37, "IDAT", 4) != 0) {
    return false;
  }
  *w = be32(d + 16);
  *h = be32(d + 20);
  at = 41;
  end = at + be32(d + 33);
  if (end > len || *w > 4096 || *h > 4096 || !*w || !*h) {
    return false;
  }
  size = ((size_t)*w * 4 + 1) * *h;
  *rows = to = d + at;
  at += 2;
  while (!last && at + 5 <= end) {
    size_t block = d[at + 1] | (size_t)d[at + 2] << 8;
    if ((d[at] & 6) != 0 || at + 5 + block > end) {
      return false;
    }
    last = d[at] & 1;
    memmove(to + n, d + at + 5, block);
    n += block;
    at += 5 + block;
  }
  if (n != size) {
    return false;
  }
  for (size_t y = 0; y < *h; y++) {
    if (to[y * ((size_t)*w * 4 + 1)] != 0) {
      return false;
    }
  }
  return true;
}

/* The styled tree's `image_alpha`: a `data:image/png;base64,` url() whose PNG is stored_png()'s, each pixel drawn from the
   image's at its center. Another url() is an image that failed to load; an image function is not drawn. */
static GLAY_Result caller_image_alpha(void * user, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image,
    uint32_t width, uint32_t height, const uint8_t ** alpha, size_t * stride, bool * valid, GLAY_Error * error) {
  static const char prefix[] = "data:image/png;base64,";
  size_t n = sizeof prefix - 1, len, need = (size_t)width * height;
  unsigned char * bytes;
  const unsigned char * rows = NULL;
  uint32_t w = 0, h = 0;
  (void)user;
  (void)element;
  (void)pseudo;
  if (image->kind != GMARK_CSS_VAL_URL) {
    memset(error, 0, sizeof *error);
    error->message = "the corpus does not draw an image function's alpha";
    error->field = "image_alpha";
    return GLAY_ERR_UNSUPPORTED;
  }
  *valid = false;
  if (!image->text.data || image->text.length <= n || memcmp(image->text.data, prefix, n) != 0) {
    return GLAY_OK;
  }
  if (!(bytes = (unsigned char *)malloc(image->text.length))) {
    return GLAY_ERR_OOM;
  }
  len = base64_bytes(image->text.data + n, image->text.length - n, bytes);
  if (stored_png(bytes, len, &w, &h, &rows)) {
    if (need > g_alpha_size) {
      free(g_alpha);
      g_alpha = (uint8_t *)malloc(need);
      g_alpha_size = g_alpha ? need : 0;
    }
    if (!g_alpha) {
      free(bytes);
      return GLAY_ERR_OOM;
    }
    for (uint32_t y = 0; y < height; y++) {
      size_t from = (size_t)((((uint64_t)2 * y + 1) * h - 1) / ((uint64_t)2 * height));
      for (uint32_t x = 0; x < width; x++) {
        size_t of = (size_t)((((uint64_t)2 * x + 1) * w - 1) / ((uint64_t)2 * width));
        g_alpha[(size_t)y * width + x] = rows[from * ((size_t)w * 4 + 1) + 1 + of * 4 + 3];
      }
    }
    *valid = true;
    *alpha = g_alpha;
    *stride = width;
  }
  free(bytes);
  return GLAY_OK;
}

/* ---- one case ---- */

/* An environment to answer in: an engine's name and its scrollbars. */
typedef struct Engine {
  const char * name;
  size_t name_len;
  GLAY_Unit thick, thin;
} Engine;

enum { MAX_ENGINES = 4 };

static Engine g_engines[MAX_ENGINES];

/* Where an engine puts the scrollbars where that is UA defined (CSS Overflow 3, 3; GLAY_Environment's
   `scrollbar_placement`), as the corpus's overflow-scrollbar-sides and overflow-viewport-vertical-rl recorded it: Firefox
   puts a box's vertical scrollbar at the left in vertical-rl and sideways-rl, and the viewport's at the right; Chromium
   puts both at the right, the default. */
static uint32_t placement_of(const Engine * engine) {
  return engine->name_len == 7 && memcmp(engine->name, "firefox", 7) == 0 ? GLAY_SCROLLBAR_RL_LEFT : 0;
}
static size_t g_engine_count;

/* A logical size in `flow`, physical: width then height. */
static void physical_size(const GMARK_CSS_Flow * flow, GLAY_LogicalSize size, int64_t * w, int64_t * h) {
  bool horizontal = glay_flow_inline_is_horizontal(flow);
  *w = glay_unit_to_raw(horizontal ? size.inline_size : size.block_size);
  *h = glay_unit_to_raw(horizontal ? size.block_size : size.inline_size);
}

/* A length in 1/64 px divided by an effective zoom, to the nearest 1/64 px (halves away from zero). */
static int64_t unscaled(int64_t raw, double zoom) {
  double q;
  if (!(zoom > 0) || zoom == 1.0) {
    return raw;
  }
  q = (double)raw / zoom;
  return (int64_t)(q < 0 ? q - 0.5 : q + 0.5);
}

/* The element's scroll container fragment, if it has one. */
static const GLAY_Fragment * scroller_of(const Placements * placed, const GMARK_Tree_Node * e) {
  for (size_t i = 0; i < placed->count; i++) {
    const GLAY_FragmentScroll * sc;
    if (placed->items[i].node == (const void *)e && !placed->items[i].pseudo && (sc = glay_fragment_scroll(placed->items[i].f)) && sc->scroll_container) {
      return placed->items[i].f;
    }
  }
  return NULL;
}

/* A case laid out in a fixed containing block: the foreignObject its `embedded-root` meta names, and its x and y in the
   initial containing block (its svg element is at the origin there). */
typedef struct Embedded {
  GMARK_Tree_Node * root; /* NULL: the case is laid out in the viewport */
  GLAY_Unit x, y;
  GLAY_ContainingBlock block;
} Embedded;

/* A foreignObject attribute that is a number of CSS px. */
static GLAY_Unit attribute_px(GMARK_Tree_Node * n, const char * name, const char * file) {
  GMARK_Tree_Attribute a;
  GLAY_Unit u = glay_unit_zero();
  char text[64], * end = NULL;
  bool clamped = false;
  if (!gmark_tree_element_get_attribute(n, NULL, name, &a) || a.value_length >= sizeof text) {
    die("a foreignObject without a numeric x, y, width or height", file);
  }
  memcpy(text, a.value, a.value_length);
  text[a.value_length] = '\0';
  double v = strtod(text, &end);
  if (end == text || *end || !glay_unit_from_px(v, &u, &clamped) || clamped) {
    die("a foreignObject's x, y, width or height that is not a number in range", file);
  }
  return u;
}

static Embedded find_embedded(GMARK_Tree_Document * markup, const char * file) {
  Embedded e = {NULL, glay_unit_zero(), glay_unit_zero(), {glay_unit_zero(), glay_unit_zero()}};
  GMARK_Tree_Node * meta = NULL;
  GMARK_Tree_Attribute content;
  char selector[128];
  if (gmark_tree_query_selector(gmark_tree_document_root(markup), "meta[name=embedded-root]", 24, NULL, &meta, NULL) !=
          GMARK_TREE_OK ||
      !meta) {
    return e;
  }
  if (!gmark_tree_element_get_attribute(meta, NULL, "content", &content) ||
      (size_t)snprintf(selector, sizeof selector, "#%.*s", (int)content.value_length, content.value) >= sizeof selector ||
      gmark_tree_query_selector(gmark_tree_document_root(markup), selector, strlen(selector), NULL, &e.root, NULL) !=
          GMARK_TREE_OK ||
      !e.root) {
    die("an embedded-root that names no element", file);
  }
  e.x = attribute_px(e.root, "x", file);
  e.y = attribute_px(e.root, "y", file);
  e.block.width = attribute_px(e.root, "width", file);
  e.block.height = attribute_px(e.root, "height", file);
  return e;
}

/* Gives each declared scroll position its scroll container's fragment in this layout, takes it to the nearest position
   the container has (as CSSOM View's scrolling does), and writes the logical offsets the view source says. Answers
   whether any logical offset changed. */
static bool apply_scrolls(const GLAY_LayoutResult * result, Declared * declared) {
  const GLAY_Fragment * icb = glay_layout_result_fragment(result);
  Placements placed = {NULL, 0, 0};
  bool changed = false;
  if (!declared->scroll_count) {
    return false;
  }
  for (size_t i = 0; i < declared->scroll_count; i++) {
    declared->scrolls[i].fragment = NULL; /* place as unscrolled while the fragments are found */
  }
  place_all(NULL, icb, declared, &placed);
  for (size_t i = 0; i < declared->scroll_count; i++) {
    Scroll * sc = &declared->scrolls[i];
    const GLAY_Fragment * f = sc->node ? scroller_of(&placed, sc->node) : icb;
    const GMARK_CSS_Flow * flow;
    GLAY_LogicalRect area, probe;
    GLAY_PhysicalRect corner;
    GLAY_Unit thousand;
    int64_t port_w, port_h, area_w, area_h, over_x, over_y, x, y;
    GLAY_Unit inline_offset, block_offset;
    bool x_reversed, y_reversed, vertical, clamped = false;
    if (!f) {
      sc->x = sc->y = 0;
      continue;
    }
    flow = glay_fragment_flow(f);
    if (!glay_fragment_scrolling_area(f, &area)) {
      die("a scrolled box is not a scroll container", sc->id);
    }
    physical_size(flow, area.size, &area_w, &area_h);
    physical_size(flow, sc->node ? glay_fragment_scroll(f)->scrollport.size : glay_fragment_size(f), &port_w, &port_h);
    /* Which physical direction the flow's starts are in: where the logical origin of a box lands. */
    thousand = glay_unit_from_raw(64000, &clamped);
    memset(&probe, 0, sizeof probe);
    memset(&corner, 0, sizeof corner);
    if (glay_logical_to_physical(flow, thousand, thousand, &probe, &corner, &clamped) != GLAY_OK) {
      die("a flow does not map to physical", sc->id);
    }
    x_reversed = glay_unit_to_raw(corner.x) != 0;
    y_reversed = glay_unit_to_raw(corner.y) != 0;
    over_x = area_w > port_w ? area_w - port_w : 0;
    over_y = area_h > port_h ? area_h - port_h : 0;
    vertical = !glay_flow_inline_is_horizontal(flow);
    {
      /* The logical offset runs from the initial position toward the end: from the reach below it to the rest of the room
         above it. Physically that is negated where the flow's end is left or up. */
      const GLAY_FragmentScroll * s = glay_fragment_scroll(f);
      int64_t reach_x = s ? glay_unit_to_raw(vertical ? s->block_start_reach : s->inline_start_reach) : 0;
      int64_t reach_y = s ? glay_unit_to_raw(vertical ? s->inline_start_reach : s->block_start_reach) : 0;
      int64_t lo_x = x_reversed ? reach_x - over_x : -reach_x, hi_x = x_reversed ? reach_x : over_x - reach_x;
      int64_t lo_y = y_reversed ? reach_y - over_y : -reach_y, hi_y = y_reversed ? reach_y : over_y - reach_y;
      x = sc->x < lo_x ? lo_x : sc->x > hi_x ? hi_x : sc->x;
      y = sc->y < lo_y ? lo_y : sc->y > hi_y ? hi_y : sc->y;
    }
    sc->x = x;
    sc->y = y;
    sc->fragment = f;
    inline_offset = glay_unit_from_raw(vertical ? (y_reversed ? -y : y) : (x_reversed ? -x : x), &clamped);
    block_offset = glay_unit_from_raw(vertical ? (x_reversed ? -x : x) : (y_reversed ? -y : y), &clamped);
    changed = changed || glay_unit_to_raw(inline_offset) != glay_unit_to_raw(sc->inline_offset) ||
        glay_unit_to_raw(block_offset) != glay_unit_to_raw(sc->block_offset);
    sc->inline_offset = inline_offset;
    sc->block_offset = block_offset;
  }
  free(placed.items);
  return changed;
}

/* One measurement of a layout: the members of an answer but its viewport and `then` (design.md §11 and corpus.py). */
/* ---- hit testing ---- */

/* A homography of the plane z = 0: what a 4x4 matrix does to (x, y, 0, 1), its x, y and w. */
typedef struct Plane {
  double m[9]; /* row by row */
  double zx, zy, zw; /* the depth of the mapped point */
} Plane;

/* Where the point (x, y) a plane map drew came from: false for a map that draws the plane as a line or a point. */
static bool unmap(const double m[16], double x, double y, double * px, double * py, double * depth, bool * back) {
  double a = m[0], b = m[4], c = m[12], d = m[1], e = m[5], f = m[13], g = m[3], h = m[7], i = m[15];
  double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if (!(fabs(det) > 1e-12)) {
    return false;
  }
  double u = ((e * i - f * h) * x + (c * h - b * i) * y + (b * f - c * e)) / det;
  double v = ((f * g - d * i) * x + (a * i - c * g) * y + (c * d - a * f)) / det;
  double w = ((d * h - e * g) * x + (b * g - a * h) * y + (a * e - b * d)) / det;
  if (!(fabs(w) > 1e-12)) {
    return false;
  }
  *px = u / w;
  *py = v / w;
  double out_w = g * *px + h * *py + i;
  if (!(out_w > 1e-9)) {
    return false; /* behind the viewer */
  }
  *depth = (m[2] * *px + m[6] * *py + m[14]) / out_w;
  *back = a * e - b * d < 0;
  return true;
}

/* Where the point (x, y) px of the viewport lies in the coordinates item `node` is drawn in, through its chain from the
   viewport: false where a scrollport or a clip leaves it out, or a transform draws nothing there. */
typedef struct Chained {
  double x, y, depth;
  bool back; /* seen from behind */
} Chained;

static bool through(const GLAY_PaintList * list, size_t node, const Declared * declared, const Shifts * shifts, double x,
    double y, Chained * out) {
  size_t chain[512], n = 0;
  const double px = x, py = y;
  double m[16];
  bool pending = false;
  for (size_t i = node; i; i = glay_paint_list_node(list, i)->parent) {
    if (n == sizeof chain / sizeof chain[0]) {
      die("a paint chain is longer than the corpus reads", NULL);
    }
    chain[n++] = i;
  }
  out->depth = 0;
  out->back = false;
  while (n--) {
    const GLAY_PaintNode * k = glay_paint_list_node(list, chain[n]);
    if (pending && (k->kind != GLAY_PAINT_NODE_TRANSFORM || k->flattens)) {
      if (!unmap(m, x, y, &x, &y, &out->depth, &out->back)) {
        return false;
      }
      pending = false;
    }
    switch (k->kind) {
      case GLAY_PAINT_NODE_TRANSFORM: {
        double next[16];
        if (!pending) {
          memcpy(next, k->matrix.m, sizeof next);
        }
        else {
          for (int c = 0; c < 4; c++) {
            for (int r = 0; r < 4; r++) {
              next[4 * c + r] = m[r] * k->matrix.m[4 * c] + m[4 + r] * k->matrix.m[4 * c + 1] +
                                m[8 + r] * k->matrix.m[4 * c + 2] + m[12 + r] * k->matrix.m[4 * c + 3];
            }
          }
        }
        memcpy(m, next, sizeof m);
        pending = true;
        break;
      }
      case GLAY_PAINT_NODE_SCROLL:
      case GLAY_PAINT_NODE_CLIP: {
        double left = glay_unit_to_raw(k->rect.x) / 64.0, top = glay_unit_to_raw(k->rect.y) / 64.0;
        if ((k->clip_x && (x < left || x >= left + glay_unit_to_raw(k->rect.width) / 64.0)) ||
            (k->clip_y && (y < top || y >= top + glay_unit_to_raw(k->rect.height) / 64.0))) {
          return false;
        }
        for (size_t s = 0; k->kind == GLAY_PAINT_NODE_SCROLL && s < declared->scroll_count; s++) {
          if (declared->scrolls[s].fragment == k->fragment) {
            x += declared->scrolls[s].x / 64.0;
            y += declared->scrolls[s].y / 64.0;
          }
        }
        break;
      }
      case GLAY_PAINT_NODE_CLIP_RECT: {
        Chained at = {x, y, 0, false};
        if (k->space != k->parent && !through(list, k->space, declared, shifts, px, py, &at)) {
          return false;
        }
        double left = glay_unit_to_raw(k->rect.x) / 64.0, top = glay_unit_to_raw(k->rect.y) / 64.0;
        if (at.x < left || at.x >= left + glay_unit_to_raw(k->rect.width) / 64.0 || at.y < top ||
            at.y >= top + glay_unit_to_raw(k->rect.height) / 64.0) {
          return false;
        }
        break;
      }
      case GLAY_PAINT_NODE_ANCHOR:
        for (size_t s = 0; s < declared->anchors.count; s++) {
          if (declared->anchors.items[s].fragment == k->fragment) {
            x -= declared->anchors.items[s].x / 64.0;
            y -= declared->anchors.items[s].y / 64.0;
          }
        }
        break;
      case GLAY_PAINT_NODE_STICKY:
        for (size_t s = 0; s < shifts->count; s++) {
          if (shifts->items[s].fragment == k->fragment) {
            x -= shifts->items[s].x / 64.0;
            y -= shifts->items[s].y / 64.0;
          }
        }
        break;
      default:
        break;
    }
  }
  if (pending && !unmap(m, x, y, &x, &y, &out->depth, &out->back)) {
    return false;
  }
  out->x = x;
  out->y = y;
  return true;
}

/* The element a box's pixels are: its own, or the nearest above it (a pseudo-element's box has its element's). */
static const GMARK_Tree_Node * element_of(const GLAY_Box * box) {
  for (; box; box = glay_box_parent(box)) {
    const GMARK_Tree_Node * n = (const GMARK_Tree_Node *)glay_box_node(box);
    if (n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT) {
      return n;
    }
  }
  return NULL;
}

/* Whether a box can be the target of a hit (CSS Basic UI 4, `pointer-events`; CSS Display, `visibility`). */
static bool hittable(const GLAY_Box * box, GMARK_CSS_Property_Id visibility, GMARK_CSS_Property_Id pointer_events) {
  const GMARK_CSS_Computed_Style * s = NULL;
  if (glay_box_force_hidden(box)) {
    return false;
  }
  for (; box && !s; box = glay_box_parent(box)) {
    s = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  }
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, visibility), * p = gmark_css_computed_root(s, pointer_events);
  return !(v && v->kind == GMARK_CSS_VAL_KEYWORD && v->text.length >= 6 && strncmp(v->text.data, "visible", 7) != 0) &&
         !(p && p->kind == GMARK_CSS_VAL_KEYWORD && p->text.length == 4 && strncmp(p->text.data, "none", 4) == 0);
}

typedef struct Hit {
  const GLAY_Box * context; /* its 3D rendering context */
  double depth;
  size_t order;             /* how late it is painted */
  const GMARK_Tree_Node * element;
} Hit;

/* Topmost first: by how late it is painted, but within one 3D rendering context by depth. */
static void hits_order(Hit * hits, size_t count) {
  for (size_t i = 1; i < count; i++) {
    Hit t = hits[i];
    size_t k = i;
    for (; k > 0 && t.context && hits[k - 1].context == t.context && hits[k - 1].depth < t.depth - 1e-9; k--) {
      hits[k] = hits[k - 1];
    }
    hits[k] = t;
  }
}

/* Whether a modal dialog leaves `e` inert (HTML, "inert subtrees"): the topmost one's flat-tree descendants alone
   are not, and an inert element is not hit. */
static bool inert(const GMARK_Tree_Node * e) {
  const GMARK_Tree_Node * modal = NULL;
  for (size_t i = g_top_count; i-- > 0;) {
    if (g_top[i].modal) {
      modal = g_top[i].node;
      break;
    }
  }
  if (!modal) {
    return false;
  }
  for (const GMARK_Tree_Node * n = e; n; n = gmark_tree_node_parent(n)) {
    if (n == modal) {
      return false;
    }
  }
  return true;
}

/* The `resolved` member of an answer: [target, property, value] for each declared resolved value, as
   getComputedStyle() gives it with the layout just made. A read that fails is written as its status. */
static void print_resolved(const Declared * declared) {
  bool first = true;
  fprintf(g_out, "\"resolved\": [");
  for (size_t i = 0; i < declared->resolved_count; i++) {
    const Resolved * rv = &declared->resolved[i];
    for (size_t at = strlen(rv->text) + 1; at < rv->length; at += strlen(rv->text + at) + 1) {
      const char * property = rv->text + at;
      GMARK_CSSOM_Decl * decl = NULL;
      char * value = NULL;
      char failed[32];
      size_t length = 0;
      GMARK_CSS_Status st = gmark_cssom_computed_style(declared->doc, rv->node, rv->pseudo[0] ? rv->pseudo : NULL,
          strlen(rv->pseudo), &decl);
      if (st == GMARK_CSS_OK) {
        st = gmark_cssom_decl_get_property_value(decl, property, strlen(property), &value, &length);
      }
      fprintf(g_out, "%s[", first ? "" : ", ");
      first = false;
      json_string(rv->text, strlen(rv->text));
      fprintf(g_out, ", ");
      json_string(property, strlen(property));
      fprintf(g_out, ", ");
      if (st == GMARK_CSS_OK) {
        json_string(value, length);
      }
      else {
        int n = snprintf(failed, sizeof failed, "(status %d)", (int)st);
        json_string(failed, n > 0 ? (size_t)n : 0);
      }
      fprintf(g_out, "]");
      gmark_cssom_buffer_free(NULL, value);
      gmark_cssom_decl_release(decl);
    }
  }
  fprintf(g_out, "]");
}

/* The `baselines` member of an answer: [id, first, last] for each declared element, as offsets from its border box's
   block-start edge. One with no baseline has the one a flex container would synthesize for it (CSS Inline 3): the
   block-end edge in horizontal typography, the middle in vertical. */
static void print_baselines(const Declared * declared, const Placements * placed) {
  fprintf(g_out, "\"baselines\": [");
  for (size_t i = 0; i < declared->baseline_count; i++) {
    const GLAY_Fragment * f = NULL;
    GMARK_Tree_Attribute id;
    for (size_t k = 0; !f && k < placed->count; k++) {
      f = placed->items[k].node == (const void *)declared->baselines[i] && !placed->items[k].pseudo ? placed->items[k].f : NULL;
    }
    if (!f || !gmark_tree_element_get_attribute(declared->baselines[i], NULL, "id", &id)) {
      die("a baseline is declared of an element with no box", NULL);
    }
    GLAY_Baselines b = glay_fragment_baselines(f);
    int64_t block = glay_unit_to_raw(glay_fragment_size(f).block_size);
    int64_t none = glay_flow_inline_is_horizontal(glay_fragment_flow(f)) ? block : block / 2;
    fprintf(g_out, "%s[", i ? ", " : "");
    json_string(id.value, id.value_length);
    fprintf(g_out, ", %lld, %lld]", (long long)(b.has_first ? glay_unit_to_raw(b.first) : none),
        (long long)(b.has_last ? glay_unit_to_raw(b.last) : none));
  }
  fprintf(g_out, "]");
}

/* An element's rectangles as the library's call lists them (element_rects.h), each with `prefix` in front; `first` is cleared by the first
   one written. A table's repeated header is drawn and so is read off a printed page, and is no client rectangle. */
static void print_rects(const GLAY_ElementRects * rects, const GMARK_Tree_Node * e, size_t page, bool * first) {
  size_t count = 0;
  const GLAY_ElementRect * r = glay_element_rects_of(rects, (GLAY_Node)e, &count);
  for (size_t k = 0; k < count; k++) {
    if (!page && r[k].part == GLAY_FRAGMENT_REPEATED) {
      continue;
    }
    fprintf(g_out, "%s[", *first ? "" : ", ");
    if (page) {
      fprintf(g_out, "%zu, ", page);
    }
    fprintf(g_out, "%lld, %lld, %lld, %lld]", (long long)glay_unit_to_raw(r[k].x), (long long)glay_unit_to_raw(r[k].y),
        (long long)glay_unit_to_raw(r[k].width), (long long)glay_unit_to_raw(r[k].height));
    *first = false;
  }
}

static GLAY_ElementRects * element_rects(const GLAY_Context * context, const GLAY_LayoutResult * result, const char * file) {
  GLAY_ElementRects * rects = NULL;
  GLAY_Error error;
  memset(&error, 0, sizeof error);
  if (glay_context_element_rects(context, result, NULL, &rects, &error) != GLAY_OK) {
    die(file, error.message);
  }
  return rects;
}

/* The `fragments` member of an answer: [id, [[x, y, width, height], ...]] for each declared element, its client rectangles
   in order, as getClientRects() lists them. The library's call answers it, but where the case scrolls: the call has every scroll
   container at its initial position. A table without a caption is one box to CSSOM View, though layout has its grid in its
   wrapper. */
static void print_fragments(const GLAY_Context * context, const GLAY_LayoutResult * result, const Declared * declared,
    const Placements * placed) {
  GLAY_ElementRects * rects = declared->fragment_count && !declared->scroll_count ? element_rects(context, result, "fragments") : NULL;
  fprintf(g_out, "\"fragments\": [");
  for (size_t i = 0; i < declared->fragment_count; i++) {
    GMARK_Tree_Attribute id;
    bool first = true;
    if (!gmark_tree_element_get_attribute(declared->fragments[i], NULL, "id", &id)) {
      die("the fragments of an element with no id", NULL);
    }
    fprintf(g_out, "%s[", i ? ", " : "");
    json_string(id.value, id.value_length);
    fprintf(g_out, ", [");
    if (rects) {
      print_rects(rects, declared->fragments[i], 0, &first);
    }
    for (size_t k = 0; !rects && k < placed->count; k++) {
      const Placed * p = &placed->items[k];
      bool grid = false;
      for (size_t j = k; j-- > 0 && !grid && placed->items[j].node == p->node;) {
        const Placed * q = &placed->items[j];
        grid = q->x == p->x && q->y == p->y && q->w == p->w && q->h == p->h && glay_fragment_child_count(q->f) && glay_fragment_child(q->f, 0) == p->f;
      }
      if (!grid && counts_toward(placed, p, declared->fragments[i])) {
        fprintf(g_out, "%s[%lld, %lld, %lld, %lld]", first ? "" : ", ", (long long)p->x, (long long)p->y, (long long)p->w, (long long)p->h);
        first = false;
      }
    }
    fprintf(g_out, "]]");
  }
  fprintf(g_out, "]");
  glay_element_rects_destroy(rects);
}

/* The `pages` member of an answer: each page's box as the element `(pages)`, and each declared element's rectangles, all with the page's
   number first. Empty for a case that does not print. The first layout on pages that fails ends it, and is the case's refusal. */
/* Evaluate the document's media queries in the medium `medium`, in the environment `env` otherwise. */
static void set_medium(GLAY_MarkupTree * adapter, const GMARK_CSS_Environment * env, GMARK_CSS_Medium medium, const char * file) {
  static GMARK_CSS_Media_Environment media; /* the adapter keeps a pointer to it */
  GMARK_CSS_Conditions_Options options = gmark_css_conditions_options_default();
  GLAY_Error error;
  media = gmark_css_media_environment_default(env);
  media.medium = medium;
  options.media = &media;
  memset(&error, 0, sizeof error);
  if (glay_markup_tree_set_conditions(adapter, &options, NULL, &error) != GLAY_OK) {
    die(file, error.message);
  }
}

static void print_pages(GLAY_Context * context, const GLAY_Environment * env, Declared * declared, const char * file) {
  GLAY_Page * pages = NULL;
  Placements * placed = NULL;
  size_t count = 0;
  static char why[256];
  bool more = declared->paged_count > 0;
  int passes = 0;
  while (more) {
    GLAY_PageInput in;
    GLAY_Error error;
    GLAY_Result r;
    memset(&in, 0, sizeof in);
    memset(&error, 0, sizeof error);
    pages = (GLAY_Page *)xrealloc(pages, sizeof *pages * (count + 1));
    placed = (Placements *)xrealloc(placed, sizeof *placed * (count + 1));
    memset(&pages[count], 0, sizeof pages[count]);
    memset(&placed[count], 0, sizeof placed[count]);
    in.size = sizeof in;
    pages[count].size = sizeof pages[count];
    in.number = (uint32_t)(count + 1);
    /* A printed case gives its pages a size: this is US Letter. */
    in.width = glay_unit_from_raw(816 * 64, NULL);
    in.height = glay_unit_from_raw(1056 * 64, NULL);
    in.after = count ? pages[count - 1].next : NULL;
    r = glay_context_layout_page(context, &in, env, &pages[count], &error);
    if (r == GLAY_ERR_UNSUPPORTED) {
      snprintf(why, sizeof why, "%s", error.field ? error.field : error.message ? error.message : "pages");
      declared->unbuilt = why;
      break;
    }
    if (r != GLAY_OK) {
      die(file, error.message);
    }
    place_all(pages[count].result, glay_layout_result_fragment(pages[count].result), declared, &placed[count]);
    more = pages[count++].next != NULL;
    if (!more && !glay_context_pages_settled(context) && ++passes < 8) {
      /* A page lacks what a later one found to be on it. */
      while (count) {
        glay_page_release(&pages[--count]);
        free(placed[count].items);
      }
      more = true;
    }
  }
  fprintf(g_out, "\"pages\": [");
  if (count) {
    fprintf(g_out, "[\"(pages)\", [");
    for (size_t i = 0; i < count; i++) {
      fprintf(g_out, "%s[%zu, 0, 0, %lld, %lld]", i ? ", " : "", i + 1, (long long)glay_unit_to_raw(pages[i].width),
          (long long)glay_unit_to_raw(pages[i].height));
    }
    fprintf(g_out, "]]");
  }
  GLAY_ElementRects ** rects = (GLAY_ElementRects **)xrealloc(NULL, sizeof *rects * (count + 1));
  for (size_t i = 0; i < count; i++) {
    rects[i] = element_rects(context, pages[i].result, file);
  }
  for (size_t k = 0; k < declared->paged_count; k++) {
    GMARK_Tree_Attribute id;
    bool first = true;
    if (!gmark_tree_element_get_attribute(declared->paged[k], NULL, "id", &id)) {
      die("the pages of an element with no id", NULL);
    }
    fprintf(g_out, ", [");
    json_string(id.value, id.value_length);
    fprintf(g_out, ", [");
    for (size_t i = 0; i < count; i++) {
      print_rects(rects[i], declared->paged[k], i + 1, &first);
    }
    fprintf(g_out, "]]");
  }
  for (size_t i = 0; i < count; i++) {
    glay_element_rects_destroy(rects[i]);
  }
  free(rects);
  fprintf(g_out, "]");
  for (size_t i = 0; i < count; i++) {
    glay_page_release(&pages[i]);
    free(placed[i].items);
  }
  free(pages);
  free(placed);
}

/* The `hits` member of an answer: for each point the case declares, the ids of the elements there, topmost first, as
   `elementsFromPoint()` lists them (CSSOM View): the paint order walked from its end. */
static void print_hits(const GLAY_Context * context, const GLAY_LayoutResult * result, const Declared * declared,
    const GMARK_CSS_Registry * registry) {
  GLAY_PaintList * list = NULL;
  GLAY_Error error;
  Shifts shifts = {NULL, 0, 0};
  Hit * hits = NULL;
  size_t cap = 0;
  GMARK_CSS_Property_Id visibility = gmark_css_registry_find_property(registry, "visibility", 10);
  GMARK_CSS_Property_Id pointer_events = gmark_css_registry_find_property(registry, "pointer-events", 14);
  fprintf(g_out, "\"hits\": [");
  if (declared->hit_count) {
    memset(&error, 0, sizeof error);
    if (glay_context_paint_list(context, result, &list, &error) != GLAY_OK) {
      die("the paint order failed", error.message);
    }
    for (size_t i = 0; i < glay_paint_list_node_count(list); i++) {
      const GLAY_PaintNode * k = glay_paint_list_node(list, i);
      if (k->kind == GLAY_PAINT_NODE_SCROLL) {
        int32_t x = 0, y = 0;
        for (size_t s = 0; s < declared->scroll_count; s++) {
          if (declared->scrolls[s].fragment == k->fragment) {
            x = (int32_t)declared->scrolls[s].x;
            y = (int32_t)declared->scrolls[s].y;
          }
        }
        shifts_of(k->fragment, x, y, &shifts);
      }
    }
  }
  for (size_t h = 0; h < declared->hit_count; h++) {
    size_t count = 0;
    for (size_t i = glay_paint_list_count(list); i-- > 0;) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      Chained at;
      double left, top;
      const GMARK_Tree_Node * e;
      if ((it->kind != GLAY_PAINT_DECORATIONS && it->kind != GLAY_PAINT_CONTENT && it->kind != GLAY_PAINT_TEXT &&
              it->kind != GLAY_PAINT_ANNOTATION) ||
          !hittable(it->box, visibility, pointer_events) || !(e = element_of(it->box)) || inert(e) ||
          !through(list, it->node, declared, &shifts, declared->hits[h].x * g_ratio, declared->hits[h].y * g_ratio, &at)) {
        continue;
      }
      left = glay_unit_to_raw(it->rect.x) / 64.0;
      top = glay_unit_to_raw(it->rect.y) / 64.0;
      if (at.x < left || at.x >= left + glay_unit_to_raw(it->rect.width) / 64.0 || at.y < top ||
          at.y >= top + glay_unit_to_raw(it->rect.height) / 64.0) {
        continue;
      }
      if (at.back) {
        const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
        const GMARK_CSS_Value * v = gmark_css_computed_root(s,
            gmark_css_registry_find_property(registry, "backface-visibility", 19));
        if (v && v->kind == GMARK_CSS_VAL_KEYWORD && v->text.length == 6 && strncmp(v->text.data, "hidden", 6) == 0) {
          continue;
        }
      }
      if (count == cap) {
        hits = (Hit *)xrealloc(hits, sizeof *hits * (cap = cap ? cap * 2 : 32));
      }
      hits[count] = (Hit){it->rendering_context, at.depth, count, e};
      count++;
    }
    hits_order(hits, count);
    fprintf(g_out, "%s[%d, %d, [", h ? ", " : "", declared->hits[h].x, declared->hits[h].y);
    bool first = true;
    for (size_t i = 0; i < count; i++) {
      GMARK_Tree_Attribute id;
      bool seen = false;
      for (size_t k = 0; k < i && !seen; k++) {
        seen = hits[k].element == hits[i].element;
      }
      if (seen || hits[i].element == declared->root ||
          !gmark_tree_element_get_attribute(hits[i].element, NULL, "id", &id) || !id.value_length) {
        continue;
      }
      fprintf(g_out, "%s", first ? "" : ", ");
      json_string((const char *)id.value, id.value_length);
      first = false;
    }
    /* CSSOM View: the root element ends the list, whether it was hit or not, for a point in the viewport. */
    {
      GMARK_Tree_Attribute id;
      if (declared->root && gmark_tree_element_get_attribute(declared->root, NULL, "id", &id) && id.value_length) {
        fprintf(g_out, "%s", first ? "" : ", ");
        json_string((const char *)id.value, id.value_length);
      }
    }
    fprintf(g_out, "]]");
  }
  fprintf(g_out, "]");
  free(hits);
  free(shifts.items);
  glay_paint_list_destroy(list);
}

/* ---- web-platform-tests check-layout-th.js (tools/wpt/checklayout.py) ------------------------------------------- */

/* getComputedStyle()'s value of `property`, to be freed by gmark_cssom_buffer_free(); an empty string if it has none. */
static char * computed_text(const Declared * declared, const GMARK_Tree_Node * n, const char * property) {
  GMARK_CSSOM_Decl * decl = NULL;
  char * value = NULL;
  size_t length = 0;
  if (gmark_cssom_computed_style(declared->doc, n, NULL, 0, &decl) != GMARK_CSS_OK ||
      gmark_cssom_decl_get_property_value(decl, property, strlen(property), &value, &length) != GMARK_CSS_OK) {
    die("a computed value could not be read", property);
  }
  gmark_cssom_decl_release(decl);
  return value;
}

static bool computed_is(const Declared * declared, const GMARK_Tree_Node * n, const char * property, const char * want) {
  char * v = computed_text(declared, n, property);
  bool is = v && strcmp(v, want) == 0;
  gmark_cssom_buffer_free(NULL, v);
  return is;
}

/* A computed length in px, as 1/64 device px; 0 for anything else. */
static int64_t computed_px(const Declared * declared, const GMARK_Tree_Node * n, const char * property) {
  char * v = computed_text(declared, n, property);
  double d = v ? strtod(v, NULL) : 0;
  gmark_cssom_buffer_free(NULL, v);
  return (int64_t)gmath_round(d * g_ratio * 64.0);
}

/* Whether `n` is the containing block of its fixed-position descendants. */
static bool holds_fixed(const Declared * declared, const GMARK_Tree_Node * n) {
  char * contain = computed_text(declared, n, "contain");
  bool contained = contain && (strstr(contain, "layout") || strstr(contain, "paint") || strstr(contain, "strict") ||
      strstr(contain, "content"));
  gmark_cssom_buffer_free(NULL, contain);
  return contained || !computed_is(declared, n, "transform", "none") || !computed_is(declared, n, "perspective", "none") ||
      !computed_is(declared, n, "filter", "none");
}

static const Placed * first_of(const Placements * placed, const GMARK_Tree_Node * n) {
  for (size_t i = 0; i < placed->count; i++) {
    if (placed->items[i].node == (const void *)n && !placed->items[i].pseudo) {
      return &placed->items[i];
    }
  }
  return NULL;
}

static bool named(const GMARK_Tree_Node * n, const char * local) {
  const char * name = n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT ? gmark_tree_element_local_name(n) : NULL;
  return name && strcmp(name, local) == 0;
}

/* The origin CSSOM View's offsetLeft and offsetTop are read from (CSSOM View, "offsetParent"): the padding box of the
   offset parent, or the initial containing block's where that is the body element of no containing block, or none. */
static void offset_origin(const Declared * declared, const Placements * placed, const GMARK_Tree_Node * e, int64_t * x,
    int64_t * y) {
  bool fixed = computed_is(declared, e, "position", "fixed"), is_static = computed_is(declared, e, "position", "static");
  *x = *y = 0;
  for (const GMARK_Tree_Node * a = gmark_tree_node_parent(e); a && gmark_tree_node_kind(a) == GMARK_TREE_KIND_ELEMENT;
      a = gmark_tree_node_parent(a)) {
    bool positioned = !computed_is(declared, a, "position", "static"), block = holds_fixed(declared, a);
    bool is = fixed ? block
                    : positioned || block || named(a, "body") ||
            (is_static && (named(a, "td") || named(a, "th") || named(a, "table")));
    if (is) {
      const Placed * p = first_of(placed, a);
      if (p && !(named(a, "body") && !positioned && !block)) {
        *x = p->lx + computed_px(declared, a, "border-left-width");
        *y = p->ly + computed_px(declared, a, "border-top-width");
      }
      return;
    }
  }
}

static void print_element_values(const Declared * declared, const Placements * placed, const GMARK_Tree_Node * n,
    int64_t icb_w, int64_t icb_h, int64_t page_w, int64_t page_h) {
  const Placed * p = first_of(placed, n);
  bool root = named(n, "html"), body = named(n, "body");
  int64_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0, ox = 0, oy = 0;
  int64_t cw = 0, ch = 0, cl = 0, ct = 0, sw = 0, sh = 0;
  double zoom = 1;
  bool any = false;
  for (size_t i = 0; i < placed->count; i++) {
    const Placed * q = &placed->items[i];
    if (!counts_toward(placed, q, n)) {
      continue;
    }
    x0 = !any || q->lx < x0 ? q->lx : x0;
    y0 = !any || q->ly < y0 ? q->ly : y0;
    x1 = !any || (int64_t)q->lx + q->lw > x1 ? (int64_t)q->lx + q->lw : x1;
    y1 = !any || (int64_t)q->ly + q->lh > y1 ? (int64_t)q->ly + q->lh : y1;
    bx0 = !any || q->x < bx0 ? q->x : bx0;
    by0 = !any || q->y < by0 ? q->y : by0;
    bx1 = !any || (int64_t)q->x + q->w > bx1 ? (int64_t)q->x + q->w : bx1;
    by1 = !any || (int64_t)q->y + q->h > by1 ? (int64_t)q->y + q->h : by1;
    any = true;
  }
  if (p) {
    const GLAY_Box * box = glay_fragment_box(p->f);
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(p->f);
    const GMARK_CSS_Flow * flow = glay_fragment_flow(p->f);
    zoom = gmark_css_computed_effective_zoom(box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL);
    if (root) {
      cw = icb_w;
      ch = icb_h;
      sw = page_w;
      sh = page_h;
    }
    else if (!computed_is(declared, n, "display", "inline")) {
      int64_t own_w, own_h;
      physical_size(flow, glay_fragment_size(p->f), &own_w, &own_h);
      cl = computed_px(declared, n, "border-left-width");
      ct = computed_px(declared, n, "border-top-width");
      cw = p->lw - cl - computed_px(declared, n, "border-right-width");
      ch = p->lh - ct - computed_px(declared, n, "border-bottom-width");
      GLAY_LogicalRect area = glay_fragment_overflow(p->f);
      GLAY_PhysicalRect pr;
      bool clamped = false;
      if (sc && sc->scroll_container) {
        GLAY_LogicalRect port = sc->scrollport;
        if (glay_logical_to_physical(flow, glay_unit_from_raw((int32_t)own_w, &clamped),
                glay_unit_from_raw((int32_t)own_h, &clamped), &port, &pr, &clamped) != GLAY_OK ||
            !glay_fragment_scrolling_area(p->f, &area)) {
          die("a scroll container's areas do not map to physical", NULL);
        }
        cl = glay_unit_to_raw(pr.x);
        ct = glay_unit_to_raw(pr.y);
        cw = glay_unit_to_raw(pr.width);
        ch = glay_unit_to_raw(pr.height);
        physical_size(flow, area.size, &sw, &sh);
      }
      else {
        /* The scrolling area of a box that scrolls nothing: its padding box, grown to its scrollable overflow. */
        bool horizontal = glay_flow_inline_is_horizontal(flow);
        GLAY_LogicalRect unit = {{glay_unit_zero(), glay_unit_zero()}, {glay_unit_from_raw(1, &clamped), glay_unit_from_raw(1, &clamped)}};
        /* Which physical sides the flow starts at: where a unit square at its origin lands. */
        if (glay_logical_to_physical(flow, glay_unit_from_raw((int32_t)own_w, &clamped),
                glay_unit_from_raw((int32_t)own_h, &clamped), &unit, &pr, &clamped) != GLAY_OK) {
          die("a box's flow does not map to physical", NULL);
        }
        int64_t left = glay_unit_to_raw(pr.x) > 0 ? own_w - cl - cw : cl, top = glay_unit_to_raw(pr.y) > 0 ? own_h - ct - ch : ct;
        GLAY_LogicalRect port = {{glay_unit_from_raw((int32_t)(horizontal ? left : top), &clamped),
                                     glay_unit_from_raw((int32_t)(horizontal ? top : left), &clamped)},
            {glay_unit_from_raw((int32_t)(horizontal ? cw : ch), &clamped), glay_unit_from_raw((int32_t)(horizontal ? ch : cw), &clamped)}};
        if (glay_fragment_unscrolled_area(p->f, &port, &area, NULL) != GLAY_OK) {
          die("a box's overflow cannot be found", NULL);
        }
        physical_size(flow, area.size, &sw, &sh);
      }
    }
    if (!root && !body) {
      offset_origin(declared, placed, n, &ox, &oy);
      ox = x0 - ox;
      oy = y0 - oy;
    }
  }
  fprintf(g_out, "\"values\": {\"x\": %lld, \"y\": %lld, \"offsetLeft\": %lld, \"offsetTop\": %lld, \"offsetWidth\": %lld, "
                 "\"offsetHeight\": %lld, \"clientLeft\": %lld, \"clientTop\": %lld, \"clientWidth\": %lld, "
                 "\"clientHeight\": %lld, \"scrollWidth\": %lld, \"scrollHeight\": %lld, \"boundingWidth\": %lld, "
                 "\"boundingHeight\": %lld}, \"computed\": {",
      (long long)unscaled(x0, zoom), (long long)unscaled(y0, zoom), (long long)unscaled(ox, zoom), (long long)unscaled(oy, zoom),
      (long long)unscaled(x1 - x0, zoom), (long long)unscaled(y1 - y0, zoom), (long long)unscaled(cl, zoom),
      (long long)unscaled(ct, zoom), (long long)unscaled(cw, zoom), (long long)unscaled(ch, zoom),
      (long long)unscaled(sw, zoom), (long long)unscaled(sh, zoom), (long long)(bx1 - bx0), (long long)(by1 - by0));
  static const char * const names[] = {"display", "padding-top", "padding-bottom", "padding-left", "padding-right",
      "margin-top", "margin-bottom", "margin-left", "margin-right"};
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    char * v = computed_text(declared, n, names[i]);
    fprintf(g_out, "%s\"%s\": ", i ? ", " : "", names[i]);
    json_string(v ? v : "", v ? strlen(v) : 0);
    gmark_cssom_buffer_free(NULL, v);
  }
  fprintf(g_out, "}");
}

/* Whether check-layout-th.js reads `n` for a selector matching `m`: `m`'s parent, `m`, and what is below `m`. */
static bool checked_for(const GMARK_Tree_Node * n, const GMARK_Tree_Node * m) {
  return n == gmark_tree_node_parent(m) || within(n, m);
}

/* The `elements` member of a checkLayout answer: each element the page's calls read that has a `data-` attribute, with
   its attributes and its values. */
static void print_check(const GLAY_Context * context, const GLAY_LayoutResult * result, GMARK_Tree_Document * markup,
    const Declared * declared) {
  const GLAY_Fragment * icb = glay_layout_result_fragment(result);
  const GMARK_CSS_Flow * flow = glay_fragment_flow(icb);
  Placements placed = {NULL, 0, 0};
  GLAY_LogicalRect area;
  GMARK_Tree_Node ** matches[64];
  size_t counts[64];
  int64_t icb_w, icb_h, page_w, page_h;
  size_t printed = 0, order = 0;
  (void)context;
  place_all(NULL, icb, declared, &placed);
  physical_size(flow, glay_fragment_size(icb), &icb_w, &icb_h);
  if (!glay_fragment_scrolling_area(icb, &area)) {
    die("the initial containing block is not a scroll container", NULL);
  }
  physical_size(flow, area.size, &page_w, &page_h);
  for (size_t s = 0; s < g_selector_count; s++) {
    if (gmark_tree_query_selector_all(gmark_tree_document_root(markup), g_selectors[s], strlen(g_selectors[s]), NULL,
            &matches[s], &counts[s], NULL) != GMARK_TREE_OK) {
      die("a checkLayout selector does not parse", g_selectors[s]);
    }
  }
  fprintf(g_out, "\"elements\": [");
  for (GMARK_Tree_Node * n = gmark_tree_document_root(markup); n; n = next_in_document(n)) {
    bool read = false;
    size_t attributes;
    if (gmark_tree_node_kind(n) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    order++;
    for (size_t s = 0; !read && s < g_selector_count; s++) {
      for (size_t i = 0; !read && i < counts[s]; i++) {
        read = checked_for(n, matches[s][i]);
      }
    }
    if (!read) {
      continue;
    }
    attributes = gmark_tree_element_attribute_count(n);
    bool data = false;
    for (size_t i = 0; i < attributes; i++) {
      GMARK_Tree_Attribute a;
      if (gmark_tree_element_attribute_at(n, i, &a) == GMARK_TREE_OK && !a.ns && strncmp(a.local, "data-", 5) == 0) {
        if (!data) {
          fprintf(g_out, "%s{\"n\": %zu, \"data\": {", printed++ ? ", " : "", order);
          data = true;
        }
        else {
          fprintf(g_out, ", ");
        }
        json_string(a.local, strlen(a.local));
        fprintf(g_out, ": ");
        json_string(a.value, a.value_length);
      }
    }
    if (data) {
      fprintf(g_out, "}, ");
      print_element_values(declared, &placed, n, icb_w, icb_h, page_w, page_h);
      fprintf(g_out, "}");
    }
  }
  fprintf(g_out, "]");
  for (size_t s = 0; s < g_selector_count; s++) {
    gmark_tree_query_free(NULL, matches[s]);
  }
  free(placed.items);
}

static void print_measure(const GLAY_Context * context, const GMARK_CSS_Registry * registry, const GLAY_LayoutResult * result, GMARK_Tree_Document * markup, const Embedded * embedded,
    const Declared * declared, GLAY_Unit vw, GLAY_Unit vh) {
  const GLAY_Fragment * icb = glay_layout_result_fragment(result);
  const GMARK_CSS_Flow * icb_flow = glay_fragment_flow(icb);
  Placements placed = {NULL, 0, 0};
  GLAY_LogicalRect area;
  int64_t w, h;
  bool first = true;
  GMARK_Tree_Node * n;

  place_all(NULL, icb, declared, &placed);
  for (size_t i = 0; embedded->root && i < placed.count; i++) {
    placed.items[i].x += (int32_t)gmath_round(glay_unit_to_raw(embedded->x) * g_ratio);
    placed.items[i].y += (int32_t)gmath_round(glay_unit_to_raw(embedded->y) * g_ratio);
  }
  if (embedded->root) {
    /* The page around the rectangle is an svg element that fits in the viewport, which shows no scrollbar. */
    w = (int32_t)(glay_unit_to_raw(vw) * g_ratio);
    h = (int32_t)(glay_unit_to_raw(vh) * g_ratio);
    fprintf(g_out, "\"icb\": [%lld, %lld]", (long long)w, (long long)h);
  }
  else {
    physical_size(icb_flow, glay_fragment_size(icb), &w, &h);
    fprintf(g_out, "\"icb\": [%lld, %lld]", (long long)w, (long long)h);
    /* The viewport's scrolling area: the initial containing block's, which is the viewport's scrollport. */
    if (!glay_fragment_scrolling_area(icb, &area)) {
      die("the initial containing block is not a scroll container", NULL);
    }
    physical_size(icb_flow, area.size, &w, &h);
  }
  fprintf(g_out, ", \"page\": [%lld, %lld], \"boxes\": [", (long long)w, (long long)h);

  /* Every element with an id, in document order: a preorder walk of the document. */
  for (int pass = 0; pass < 2; pass++) {
    first = true;
    n = gmark_tree_document_root(markup);
    if (pass == 1) {
      fprintf(g_out, "], \"scrollers\": [");
    }
    while (n) {
      GMARK_Tree_Attribute id;
      GMARK_Tree_Node * next;
      if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT &&
          (embedded->root ? n != embedded->root && within(n, embedded->root) : !in_svg(n)) &&
          gmark_tree_element_get_attribute(n, NULL, "id", &id)) {
        if (pass == 0) {
          /* The union of the element's fragments (in 1/64 px, which cannot overflow int64), as CSSOM View's
             getBoundingClientRect() takes it: "If all rectangles in list have zero width or height, return the first
             rectangle in list. Otherwise, return a DOMRect object describing the smallest rectangle that includes all
             of the rectangles in list of which the height or width is not zero." So when one fragment has both a width
             and a height, the union is by the text of those with either. Both pinned browsers leave out one with a zero
             side, an empty block that breaks an inline box or a line that holds only a forced break among them, as
             csswg-drafts 6588 chose for `offsetWidth`, and so is it here. */
          int64_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
          bool any = false, sized = false;
          for (size_t i = 0; i < placed.count && !sized; i++) {
            sized = counts_toward(&placed, &placed.items[i], n) && placed.items[i].w > 0 && placed.items[i].h > 0;
          }
          for (size_t i = 0; i < placed.count; i++) {
            const Placed * p = &placed.items[i];
            if (!counts_toward(&placed, p, n) || (sized && !(p->w > 0 && p->h > 0)) || (!sized && any)) {
              continue;
            }
            if (!any || p->x < x0) {
              x0 = p->x;
            }
            if (!any || p->y < y0) {
              y0 = p->y;
            }
            if (!any || (int64_t)p->x + p->w > x1) {
              x1 = (int64_t)p->x + p->w;
            }
            if (!any || (int64_t)p->y + p->h > y1) {
              y1 = (int64_t)p->y + p->h;
            }
            any = true;
          }
          const char * name = gmark_tree_element_local_name(n);
          if (!any && name && strcmp(name, "br") == 0 && !declared->scroll_count) {
            /* A forced break has no box: its bounding rectangle is the one the library's call gives it. */
            GLAY_ElementRects * rects = element_rects(context, result, "boxes");
            size_t count = 0;
            const GLAY_ElementRect * r = glay_element_rects_of(rects, (GLAY_Node)n, &count);
            if (count) {
              x0 = glay_unit_to_raw(r[0].x);
              y0 = glay_unit_to_raw(r[0].y);
              x1 = x0 + glay_unit_to_raw(r[0].width);
              y1 = y0 + glay_unit_to_raw(r[0].height);
            }
            glay_element_rects_destroy(rects);
          }
          fprintf(g_out, "%s[", first ? "" : ", ");
          json_string(id.value, id.value_length);
          fprintf(g_out, ", %lld, %lld, %lld, %lld]", (long long)x0, (long long)y0, (long long)(x1 - x0), (long long)(y1 - y0));
          first = false;
        } else {
          /* A scroll container: its scrolling area's size, its scrollport's size, and the scrollport's offset in its
             border box (clientLeft and clientTop: the border and a scrollbar on the left or top), physical. A marquee
             is left out, as the driver leaves it out: what it scrolls over is its animation's. So is a table's cell. */
          const char * local = gmark_tree_element_local_name(n);
          const GLAY_Fragment * f = (local && strcmp(local, "marquee") == 0) || computed_is(declared, n, "display", "table-cell")
              ? NULL
              : scroller_of(&placed, n);
          if (f) {
            const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
            const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
            GLAY_LogicalSize own = glay_fragment_size(f);
            GLAY_LogicalRect port = sc->scrollport;
            GLAY_PhysicalRect pr;
            bool clamped = false;
            int64_t pw, ph, sw, sh;
            physical_size(flow, own, &pw, &ph);
            if (!glay_fragment_scrolling_area(f, &area) ||
                glay_logical_to_physical(flow, glay_unit_from_raw(pw, &clamped), glay_unit_from_raw(ph, &clamped), &port, &pr,
                    &clamped) != GLAY_OK) {
              die("a scroll container's scrollport does not map to physical", NULL);
            }
            physical_size(flow, area.size, &sw, &sh);
            /* CSS Viewport 1, "DOM and CSSOM interaction": every element geometry API but getBoundingClientRect() and
               getClientRects() returns unscaled lengths, the used length divided by the element's effective zoom. */
            const GLAY_Box * box = glay_fragment_box(f);
            double zoom = gmark_css_computed_effective_zoom(box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL);
            fprintf(g_out, "%s[", first ? "" : ", ");
            json_string(id.value, id.value_length);
            fprintf(g_out, ", %lld, %lld, %lld, %lld, %lld, %lld]", (long long)unscaled(sw, zoom), (long long)unscaled(sh, zoom),
                (long long)unscaled(glay_unit_to_raw(pr.width), zoom), (long long)unscaled(glay_unit_to_raw(pr.height), zoom),
                (long long)unscaled(glay_unit_to_raw(pr.x), zoom), (long long)unscaled(glay_unit_to_raw(pr.y), zoom));
            first = false;
          }
        }
      }
      /* The next node in preorder: the first child, else the next sibling of the nearest node that has one. */
      next = gmark_tree_node_first_child(n);
      while (!next && n) {
        next = gmark_tree_node_next_sibling(n);
        if (!next) {
          n = gmark_tree_node_parent(n);
        }
      }
      n = next;
    }
  }
  /* The scroll positions the case declares, of the boxes that are scroll containers (the ones listed above), in CSSOM
     View's unscaled px. */
  fprintf(g_out, "], \"scrolls\": [");
  first = true;
  for (size_t i = 0; i < declared->scroll_count; i++) {
    const Scroll * sc = &declared->scrolls[i];
    const GLAY_Box * box;
    double zoom;
    if (!sc->fragment) {
      continue;
    }
    box = glay_fragment_box(sc->fragment);
    zoom = gmark_css_computed_effective_zoom(sc->node && box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL);
    fprintf(g_out, "%s[", first ? "" : ", ");
    json_string(sc->id, strlen(sc->id));
    fprintf(g_out, ", %lld, %lld]", (long long)unscaled(sc->x, zoom), (long long)unscaled(sc->y, zoom));
    first = false;
  }
  fprintf(g_out, "], ");
  print_hits(context, result, declared, registry);
  fprintf(g_out, ", ");
  print_resolved(declared);
  fprintf(g_out, ", ");
  print_baselines(declared, &placed);
  fprintf(g_out, ", ");
  print_fragments(context, result, declared, &placed);
  free(placed.items);
}

static void answer(const char * dir, const char * file, GLAY_Unit vw, GLAY_Unit vh, const GLAY_Fonts * fonts) {
  char path[4096];
  size_t len = 0, name_len = strlen(file) - (g_wpt_root ? 0 : strlen(".html"));
  char * html;
  GMARK_Tree_Document * markup = NULL;
  GMARK_HTML_Result hr;
  GMARK_CSS_Markup_Adapter * css = NULL;
  GMARK_CSS_Selector_Match_Options mo;
  GMARK_CSSOM_Config config;
  GMARK_CSS_Environment cenv;
  GLAY_FontMetrics * metrics = NULL;
  GMARK_CSSOM_Document * doc = NULL;
  GMARK_CSSOM_Markup_Options bo;
  GMARK_CSSOM_Markup_Binding * binding = NULL;
  GMARK_CSS_Markup_Options shown;
  GMARK_CSS_Element_Interface elements;
  GMARK_CSS_Registry * registry = NULL;
  GLAY_MarkupTreeOptions to;
  GLAY_MarkupTree * adapter = NULL;
  GLAY_ContextOptions co;
  GLAY_Context * context = NULL;
  GLAY_Environment env;
  GLAY_ViewSource view;
  GLAY_LayoutResult * results[MAX_ENGINES] = {NULL};
  FILE * held[MAX_ENGINES] = {NULL};
  GLAY_Error error;
  GLAY_Result r;
  Refusals rs = {NULL, 0, 0};
  GMARK_Tree_Mode mode;

  if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, file) >= sizeof path) {
    die("a path is too long", file);
  }
  html = read_file(path, &len);
  load_page_fonts(html, path);
  memset(&hr, 0, sizeof hr);
  if (gmark_html_parse(html, len, NULL, &markup, &hr) != GMARK_HTML_OK) {
    die(path, "Markup's HTML parser refused it");
  }
  gmark_html_result_free(&hr);
  mode = gmark_tree_document_mode(markup);

  read_top_layer(markup, path);
  memset(&shown, 0, sizeof shown);
  shown.state = shown_state;
  if (gmark_css_registry_new(NULL, &registry) != GMARK_CSS_OK || gmark_css_markup_adapter_new(markup, &shown, &css) != GMARK_CSS_OK) {
    die(path, "the CSS adapter");
  }
  mo = gmark_css_markup_match_options(css);
  config = gmark_cssom_config_default();
  config.registry = registry;
  elements = *gmark_css_markup_interface(css);
  elements.top_layer = in_top_layer;
  config.element_interface = &elements;
  config.match_options = &mo;
  config.tree_version = &gmark_cssom_markup_tree_version;
  config.tree_version_user = markup; /* no element_state: every element is rendered */
  cenv = gmark_css_environment_default();
  cenv.device_pixel_ratio = g_ratio;
  memset(&error, 0, sizeof error);
  if (glay_font_metrics_create(fonts, NULL, &metrics, &error) != GLAY_OK ||
      glay_font_metrics_environment(metrics, &cenv, &error) != GLAY_OK) {
    die(path, error.message);
  }
  config.environment = &cenv;
  /* A case that reads resolved values has the layout answer them (cssom.h). */
  GLAY_CSSOM * cssom = NULL;
  GMARK_Tree_Node * reads = NULL;
  if (gmark_tree_query_selector(gmark_tree_document_root(markup), "meta[name=resolved]", 19, NULL, &reads, NULL) !=
      GMARK_TREE_OK) {
    die(path, "the query for resolved declarations");
  }
  if (reads || g_wpt_root) {
    GLAY_CSSOMOptions options = glay_cssom_options_default();
    if (glay_cssom_create(&options, &cssom, &error) != GLAY_OK) {
      die(path, error.message);
    }
    config.layout = glay_cssom_interface(cssom);
  }
  if (gmark_cssom_document_new(&config, &doc) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_CSS_MODULES, NULL, NULL) != GMARK_CSS_OK ||
      (mode == GMARK_TREE_MODE_QUIRKS &&
          gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_QUIRKS, NULL, NULL) != GMARK_CSS_OK) ||
      gmark_cssom_document_register_html_presentational_hints(doc, NULL, NULL) != GMARK_CSS_OK ||
      gmark_cssom_document_register_mathml_presentational_hints(doc, NULL) != GMARK_CSS_OK) {
    die(path, "the CSSOM document or the user-agent sheet");
  }
  bo = gmark_cssom_markup_options_default();
  if (g_wpt_root) {
    bo.link = wpt_link;
  }
  if (gmark_cssom_markup_binding_new(doc, gmark_cssom_document_scope(doc), markup, &bo, &binding) != GMARK_CSS_OK ||
      gmark_cssom_markup_sync(binding, NULL) != GMARK_CSS_OK) {
    die(path, "the CSSOM binding");
  }
  to = glay_markup_tree_options_default();
  to.document = doc;
  to.tree = markup;
  to.registry = registry; /* container queries, answered from the boxes the context lays out */
  Embedded embedded = find_embedded(markup, path);
  to.root = embedded.root;
  to.replaced = &caller_replaced;
  to.image = &caller_image;
  to.image_alpha = &caller_image_alpha;
  to.top_layer = top_element;
  Declared declared = read_declarations(markup, path);
  declared.position_property = gmark_css_registry_find_property(registry, "position", 8);
  declared.float_property = gmark_css_registry_find_property(registry, "float", 5);
  declared.doc = doc;
  memset(&error, 0, sizeof error);
  if (glay_markup_tree_create(&to, &adapter, &error) != GLAY_OK) {
    die(path, error.message);
  }

  co = glay_context_options_default();
  co.tree = glay_markup_tree_interface(adapter);
  co.lay_out_skipped_contents = cssom != NULL; /* what reads a resolved value reads it of skipped contents too */
  co.registry = registry;
  co.strict = false;
  co.refused = &refused;
  co.refused_user = &rs;
  co.fonts = fonts;
  co.font_metrics = metrics;
  co.mode = mode == GMARK_TREE_MODE_QUIRKS           ? GLAY_DOCUMENT_QUIRKS
      : mode == GMARK_TREE_MODE_LIMITED_QUIRKS ? GLAY_DOCUMENT_LIMITED_QUIRKS
                                               : GLAY_DOCUMENT_NO_QUIRKS;
  if (glay_context_create(&co, &context, &error) != GLAY_OK) {
    die(path, error.message);
  }
  /* Each engine's environment in turn: the context lays the case out again for each, as its scrollbars differ. The first
     to refuse is the answer; a refusal is never mixed with another environment's boxes. A case that declares a restyle is
     measured, restyled, measured again through glay_context_changed(), and put back for the next environment. */
  for (size_t e = 0; e < g_engine_count && !rs.len && !declared.unbuilt; e++) {
    memset(&view, 0, sizeof view);
    view.size = sizeof view;
    view.user = &declared;
    view.state = scroll_state;
    view.relevant = on_screen;
    view.anchor_scroll = anchor_scroll;
    declared.remembered_count = 0;
    memset(&env, 0, sizeof env);
    env.view = &view;
    env.version = 1 + e * 8;
    env.viewport_width = vw;
    env.viewport_height = vh;
    env.device_pixel_ratio = g_ratio;
    env.scrollbar_thickness = g_engines[e].thick;
    env.scrollbar_thin_thickness = g_engines[e].thin;
    env.scrollbar_placement = placement_of(&g_engines[e]);
    for (size_t i = 0; i < declared.scroll_count; i++) {
      /* The declared position, which the first layout with the container clamps; the view source says none until then. */
      Scroll * sc = &declared.scrolls[i];
      sc->fragment = NULL;
      memset(&sc->inline_offset, 0, sizeof sc->inline_offset);
      memset(&sc->block_offset, 0, sizeof sc->block_offset);
      sc->x = sc->declared_x;
      sc->y = sc->declared_y;
    }
    if (!(held[e] = tmpfile())) {
      die(path, "a temporary file for an answer");
    }
    g_out = held[e];
    fprintf(g_out, "{\"viewport\": [%.0f, %.0f], ", glay_unit_to_raw(vw) * g_ratio, glay_unit_to_raw(vh) * g_ratio);
    bool restyled = false;
    for (int phase = 0; phase < (declared.restyle_count ? 2 : 1) && !rs.len; phase++) {
      for (int pass = 0; pass < 2 && !rs.len; pass++) {
        r = embedded.root ? glay_context_layout_embedded(context, &embedded.block, &env, &results[e], &error)
                          : glay_context_layout(context, &env, &results[e], &error);
        if (r != GLAY_OK) {
          /* A failure of the reporting form is not a refusal: say what it was, and fail the run (the check fails). */
          fprintf(stderr, "answers: %s: layout failed in %s's environment: %s (%s)\n", path, g_engines[e].name,
              error.message ? error.message : "", error.field ? error.field : "");
          exit(1);
        }
        /* A caller keeps what each layout remembered, so the offsets are those of the first, unscrolled. */
        remember_scrolls(context, &declared);
        /* A scroll position the layout changed is one the view source now says: lay out again. */
        if (rs.len || !apply_scrolls(results[e], &declared) || pass) {
          break;
        }
        glay_layout_result_unref(results[e]);
        results[e] = NULL;
        env.version++;
      }
      if (!rs.len) {
        anchor_shifts(context, results[e], &declared);
        /* Written now: the result's fragments name the context's boxes, which the next layout may build again
           (container queries read the scrollbars), and then they are gone. */
        if (phase) {
          fprintf(g_out, ", \"then\": {");
        }
        if (cssom && glay_cssom_set_layout(cssom, context, results[e], &env, &error) != GLAY_OK) {
          die(path, error.message);
        }
        if (g_wpt_root) {
          print_check(context, results[e], markup, &declared);
        }
        else {
          print_measure(context, registry, results[e], markup, &embedded, &declared, vw, vh);
          fprintf(g_out, ", ");
          if (declared.paged_count && declared.restyle_count) {
            die(path, "a case that restyles cannot be printed too");
          }
          if (declared.paged_count) {
            /* A browser prints in the medium `print`, where the user agent's sheet keeps a table's header and footer
               unbroken (CSS Tables 3), which is what repeats one that says nothing. */
            set_medium(adapter, &cenv, GMARK_CSS_MEDIUM_PRINT, path);
            env.version++;
            print_pages(context, &env, &declared, path);
            set_medium(adapter, &cenv, GMARK_CSS_MEDIUM_SCREEN, path);
            env.version++;
          }
          else {
            print_pages(context, &env, &declared, path);
          }
        }
        if (phase) {
          fprintf(g_out, "}");
        }
      }
      glay_layout_result_unref(results[e]);
      results[e] = NULL;
      if (!phase && declared.restyle_count && !rs.len) {
        restyle(binding, doc, context, &declared, false, path);
        restyled = true;
        env.version++;
      }
    }
    if (restyled) {
      restyle(binding, doc, context, &declared, true, path);
    }
    if (!declared.restyle_count) {
      fprintf(g_out, ", \"then\": null");
    }
    fprintf(g_out, "}");
    g_out = stdout;
    if (fflush(held[e]) != 0 || ferror(held[e])) {
      die(path, "writing an answer");
    }
  }

  fprintf(g_out, "{\"case\": ");
  json_string(file, name_len);
  if (declared.unbuilt) {
    fprintf(g_out, ", \"refused\": ");
    json_string(declared.unbuilt, strlen(declared.unbuilt));
  } else if (rs.len) {
    fprintf(g_out, ", \"refused\": ");
    json_string(rs.text, rs.len);
  } else {
    for (size_t e = 0; e < g_engine_count; e++) {
      char chunk[4096];
      size_t n;
      fprintf(g_out, ", ");
      json_string(g_engines[e].name, g_engines[e].name_len);
      fprintf(g_out, ": ");
      rewind(held[e]);
      while ((n = fread(chunk, 1, sizeof chunk, held[e])) > 0) {
        fwrite(chunk, 1, n, g_out);
      }
      if (ferror(held[e])) {
        die(path, "reading an answer back");
      }
    }
  }
  fprintf(g_out, "}\n");
  for (size_t e = 0; e < g_engine_count; e++) {
    if (held[e]) {
      fclose(held[e]);
    }
  }
  glay_context_destroy(context);
  glay_markup_tree_destroy(adapter);
  gmark_cssom_markup_binding_free(binding);
  gmark_cssom_document_release(doc);
  glay_cssom_destroy(cssom);
  gmark_css_markup_adapter_free(css);
  gmark_css_registry_free(registry);
  gmark_tree_document_free(markup);
  glay_font_metrics_destroy(metrics);
  for (size_t i = 0; i < declared.restyle_count; i++) {
    free(declared.restyles[i].before);
  }
  free(declared.scrolls);
  free(declared.hits);
  free(declared.resolved);
  free(declared.baselines);
  free(declared.fragments);
  free(declared.paged);
  free(declared.restyles);
  free(declared.choices);
  free(declared.remembered);
  free(declared.anchors.items);
  free(rs.text);
  free(html);
  if (g_font_count > g_font_common) {
    drop_fonts(g_font_common);
  }
}

static GLAY_Unit css_px(const char * text) {
  char * end = NULL;
  long v = strtol(text, &end, 10);
  GLAY_Unit u;
  bool clamped = false;
  if (!end || *end || v <= 0 || v > 100000 || !glay_unit_from_px((double)v, &u, &clamped) || clamped) {
    die("a viewport size or a scrollbar thickness is a positive whole number of CSS px", text);
  }
  return u;
}

/* ENGINE=AUTO,THIN: the engine's scrollbar thicknesses in whole CSS px. */
static void add_engine(char * text) {
  char * eq = strchr(text, '=');
  char * comma = eq ? strchr(eq, ',') : NULL;
  if (!eq || eq == text || !comma || g_engine_count == MAX_ENGINES) {
    die("an environment is ENGINE=AUTO,THIN", text);
  }
  *eq = '\0';
  *comma = '\0';
  g_engines[g_engine_count].name = text;
  g_engines[g_engine_count].name_len = strlen(text);
  g_engines[g_engine_count].thick = css_px(eq + 1);
  g_engines[g_engine_count].thin = css_px(comma + 1);
  g_engine_count++;
}

/* `--check-layout ROOT FONTS FONTS_DIR PAGE [--select SELECTOR]... ENGINE=AUTO,THIN` (above). */
static int check_layout(int argc, char ** argv) {
  GLAY_Fonts fonts;
  const char * slash;
  int at = 6;
  g_wpt_root = argv[2];
  while (at + 1 < argc && strcmp(argv[at], "--select") == 0) {
    if (g_selector_count == sizeof g_selectors / sizeof g_selectors[0]) {
      die("too many selectors", argv[5]);
    }
    g_selectors[g_selector_count++] = argv[at + 1];
    at += 2;
  }
  if (at + 1 != argc || !g_selector_count) {
    die("usage: answers --check-layout ROOT FONTS FONTS_DIR PAGE --select SELECTOR... ENGINE=AUTO,THIN", NULL);
  }
  add_engine(argv[at]);
  load_fonts(argv[3], argv[4]);
  memset(&fonts, 0, sizeof fonts);
  fonts.size = sizeof fonts;
  fonts.match = &match_pinned;
  slash = strrchr(argv[5], '/');
  if (!slash || (size_t)(slash - argv[5]) >= sizeof g_wpt_dir) {
    die("a page is named by its path", argv[5]);
  }
  snprintf(g_wpt_dir, sizeof g_wpt_dir, "%.*s", (int)(slash - argv[5]), argv[5]);
  g_images = g_wpt_dir;
  answer(g_wpt_dir, slash + 1, css_px("800"), css_px("600"), &fonts);
  drop_fonts(0);
  if (fflush(stdout) != 0 || ferror(stdout)) {
    die("writing the answers", strerror(errno));
  }
  return 0;
}

int main(int argc, char ** argv) {
  DIR * d;
  struct dirent * e;
  char ** names = NULL;
  size_t count = 0;
  GLAY_Unit vw, vh;
  GLAY_Fonts fonts;
  int at = 5;
  g_out = stdout;
  if (argc >= 7 && strcmp(argv[1], "--check-layout") == 0) {
    return check_layout(argc, argv);
  }
  if (argc >= 3 && strcmp(argv[1], "--ratio") == 0) {
    char * end = NULL;
    g_ratio = strtod(argv[2], &end);
    if (*end || !(g_ratio >= 0.25) || !(g_ratio <= 8) || g_ratio * 64 != gmath_floor(g_ratio * 64)) {
      die("a ratio is from 0.25 to 8, in 64ths", argv[2]);
    }
    argc -= 2;
    argv += 2;
  }
  if (argc >= 7 && !strchr(argv[5], '=')) {
    at = 7;
  }
  if (argc < 5 || at == argc || (size_t)(argc - at) > MAX_ENGINES) {
    fprintf(stderr, "usage: answers [--ratio R] FONTS FONTS_DIR CASES_DIR IMAGES_DIR [WIDTH HEIGHT] ENGINE=AUTO,THIN...\n");
    return 2;
  }
  vw = css_px(at == 7 ? argv[5] : "1280");
  vh = css_px(at == 7 ? argv[6] : "800");
  for (int i = at; i < argc; i++) {
    add_engine(argv[i]);
  }
  g_images = argv[4];
  load_fonts(argv[1], argv[2]);
  memset(&fonts, 0, sizeof fonts);
  fonts.size = sizeof fonts;
  fonts.match = &match_pinned;
  argv += 2; /* the cases directory is argv[1] from here */
  if (!(d = opendir(argv[1]))) {
    die(argv[1], strerror(errno));
  }
  for (errno = 0; (e = readdir(d)); errno = 0) {
    size_t n = strlen(e->d_name);
    if (n > 5 && strcmp(e->d_name + n - 5, ".html") == 0) {
      names = (char **)xrealloc(names, sizeof *names * (count + 1));
      names[count] = (char *)xrealloc(NULL, n + 1);
      memcpy(names[count++], e->d_name, n + 1);
    }
  }
  if (errno) {
    die(argv[1], strerror(errno));
  }
  closedir(d);
  if (!count) {
    die(argv[1], "no case");
  }
  qsort(names, count, sizeof *names, by_name);
  fprintf(g_out, "#{\"unit\": %.0f, \"scrollbar\": {", 64 * g_ratio);
  for (size_t i = 0; i < g_engine_count; i++) {
    fprintf(g_out, "%s", i ? ", " : "");
    json_string(g_engines[i].name, g_engines[i].name_len);
    fprintf(g_out, ": [%d, %d]", glay_unit_to_raw(g_engines[i].thick) / 64, glay_unit_to_raw(g_engines[i].thin) / 64);
  }
  fprintf(g_out, "}}\n");
  for (size_t i = 0; i < count; i++) {
    answer(argv[1], names[i], vw, vh, &fonts);
    free(names[i]);
  }
  free(names);
  drop_fonts(0);
  if (fflush(stdout) != 0 || ferror(stdout)) {
    die("writing the answers", strerror(errno));
  }
  return 0;
}
