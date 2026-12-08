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
 * Layout's answers to the corpus (design.md §11): `answers CASES_DIR [WIDTH HEIGHT]` lays out every
 * CASES_DIR/<name>.html, in name order, in a viewport of WIDTH by HEIGHT CSS px (1280 by 800, the recordings'
 * viewport, by default), and writes what corpus.py reads:
 *
 *   #{"unit": 64}
 *   {"case": NAME, "icb": [W, H], "boxes": [[ID, X, Y, WIDTH, HEIGHT], ...]}   or   {"case": NAME, "refused": WHY}
 *
 * The boxes are every element with an `id`, in document order, as the driver measures them: the border box in the
 * initial containing block, physical, in 1/64 px. An element that generates no box is [ID, 0, 0, 0, 0], which is
 * what a browser's getBoundingClientRect() gives it. A case is laid out by the reporting form of the context, so
 * every refusal in it is named, and a case with any refusal is answered with them all instead of with boxes: a
 * partial layout is never offered as an answer.
 *
 * Each case is parsed by Markup's HTML parser and styled with the HTML Standard's user-agent sheet (its quirks
 * sheet as well for a document in quirks mode), its presentational hints (which give `body` its 8px margins), and
 * the case's own <style> elements, as a browser styles a page. A <link> stylesheet is not
 * fetched: the corpus links only the pinned Ahem's @font-face sheet, which sets no layout property.
 */

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/tree.h>

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
static void json_string(const char * s, size_t n) {
  putchar('"');
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"' || c == '\\') {
      printf("\\%c", c);
    } else if (c < 0x20) {
      printf("\\u%04x", c);
    } else {
      putchar(c);
    }
  }
  putchar('"');
}

/* ---- the boxes a layout made: every box with a node, at its border box in the initial containing block ---- */

typedef struct Placed {
  const void * node;
  int32_t x, y, w, h;
} Placed;

typedef struct Placements {
  Placed * items;
  size_t count, cap;
} Placements;

/* Each child's logical rectangle turned into a physical one in its parent's, and offset by the parent's position.
   Iterative: a fragment tree is as deep as the document, and the limits allow more depth than a C stack. */
static void place_all(const GLAY_Fragment * root, Placements * out) {
  typedef struct Frame {
    const GLAY_Fragment * f;
    int32_t x, y;
  } Frame;
  Frame * stack = NULL;
  size_t depth = 0, cap = 0;
  stack = (Frame *)xrealloc(stack, sizeof *stack * (cap = 64));
  stack[depth++] = (Frame){root, 0, 0};
  while (depth) {
    Frame fr = stack[--depth];
    const GMARK_CSS_Flow * flow = glay_fragment_flow(fr.f);
    GLAY_LogicalSize own = glay_fragment_size(fr.f);
    bool horizontal = glay_flow_inline_is_horizontal(flow);
    GLAY_Unit pw = horizontal ? own.inline_size : own.block_size;
    GLAY_Unit ph = horizontal ? own.block_size : own.inline_size;
    size_t n = glay_fragment_child_count(fr.f);
    for (size_t i = 0; i < n; i++) {
      const GLAY_Fragment * k = glay_fragment_child(fr.f, i);
      GLAY_LogicalRect lr;
      GLAY_PhysicalRect pr;
      bool clamped = false;
      const GLAY_Box * b;
      int32_t x, y;
      memset(&lr, 0, sizeof lr);
      memset(&pr, 0, sizeof pr);
      lr.offset = glay_fragment_child_offset(fr.f, i);
      lr.size = glay_fragment_size_in(k, flow);
      if (glay_logical_to_physical(flow, pw, ph, &lr, &pr, &clamped) != GLAY_OK) {
        die("a fragment's rectangle does not map to physical", NULL);
      }
      x = fr.x + glay_unit_to_raw(pr.x);
      y = fr.y + glay_unit_to_raw(pr.y);
      b = glay_fragment_box(k);
      /* A pseudo-element's box carries its element as its node; the browsers measure only the element. */
      if (b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
        if (out->count == out->cap) {
          out->cap = out->cap ? out->cap * 2 : 64;
          out->items = (Placed *)xrealloc(out->items, sizeof *out->items * out->cap);
        }
        out->items[out->count++] = (Placed){glay_box_node(b), x, y, glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
      }
      if (depth == cap) {
        stack = (Frame *)xrealloc(stack, sizeof *stack * (cap *= 2));
      }
      stack[depth++] = (Frame){k, x, y};
    }
  }
  free(stack);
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

/* ---- one case ---- */

static void answer(const char * dir, const char * file, GLAY_Unit vw, GLAY_Unit vh) {
  char path[4096];
  size_t len = 0, name_len = strlen(file) - strlen(".html");
  char * html;
  GMARK_Tree_Document * markup = NULL;
  GMARK_HTML_Result hr;
  GMARK_CSS_Markup_Adapter * css = NULL;
  GMARK_CSS_Selector_Match_Options mo;
  GMARK_CSSOM_Config config;
  GMARK_CSSOM_Document * doc = NULL;
  GMARK_CSSOM_Markup_Options bo;
  GMARK_CSSOM_Markup_Binding * binding = NULL;
  GMARK_CSS_Registry * registry = NULL;
  GLAY_MarkupTreeOptions to;
  GLAY_MarkupTree * adapter = NULL;
  GLAY_ContextOptions co;
  GLAY_Context * context = NULL;
  GLAY_Environment env;
  GLAY_LayoutResult * result = NULL;
  GLAY_Error error;
  GLAY_Result r;
  Refusals rs = {NULL, 0, 0};
  Placements placed = {NULL, 0, 0};
  GMARK_Tree_Mode mode;

  if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, file) >= sizeof path) {
    die("a path is too long", file);
  }
  html = read_file(path, &len);
  memset(&hr, 0, sizeof hr);
  if (gmark_html_parse(html, len, NULL, &markup, &hr) != GMARK_HTML_OK) {
    die(path, "Markup's HTML parser refused it");
  }
  gmark_html_result_free(&hr);
  mode = gmark_tree_document_mode(markup);

  if (gmark_css_registry_new(NULL, &registry) != GMARK_CSS_OK || gmark_css_markup_adapter_new(markup, NULL, &css) != GMARK_CSS_OK) {
    die(path, "the CSS adapter");
  }
  mo = gmark_css_markup_match_options(css);
  config = gmark_cssom_config_default();
  config.registry = registry;
  config.element_interface = gmark_css_markup_interface(css);
  config.match_options = &mo;
  config.tree_version = &gmark_cssom_markup_tree_version;
  config.tree_version_user = markup; /* no element_state: every element is rendered */
  if (gmark_cssom_document_new(&config, &doc) != GMARK_CSS_OK ||
      gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK ||
      (mode == GMARK_TREE_MODE_QUIRKS &&
          gmark_cssom_document_register_html_ua_sheet(doc, GMARK_CSS_HTML_UA_QUIRKS, NULL, NULL) != GMARK_CSS_OK) ||
      gmark_cssom_document_register_html_presentational_hints(doc, NULL, NULL) != GMARK_CSS_OK) {
    die(path, "the CSSOM document or the user-agent sheet");
  }
  bo = gmark_cssom_markup_options_default();
  if (gmark_cssom_markup_binding_new(doc, gmark_cssom_document_scope(doc), markup, &bo, &binding) != GMARK_CSS_OK ||
      gmark_cssom_markup_sync(binding, NULL) != GMARK_CSS_OK) {
    die(path, "the CSSOM binding");
  }
  to = glay_markup_tree_options_default();
  to.document = doc;
  to.tree = markup;
  memset(&error, 0, sizeof error);
  if (glay_markup_tree_create(&to, &adapter, &error) != GLAY_OK) {
    die(path, error.message);
  }

  co = glay_context_options_default();
  co.tree = glay_markup_tree_interface(adapter);
  co.registry = registry;
  co.strict = false;
  co.refused = &refused;
  co.refused_user = &rs;
  co.mode = mode == GMARK_TREE_MODE_QUIRKS           ? GLAY_DOCUMENT_QUIRKS
      : mode == GMARK_TREE_MODE_LIMITED_QUIRKS ? GLAY_DOCUMENT_LIMITED_QUIRKS
                                               : GLAY_DOCUMENT_NO_QUIRKS;
  if (glay_context_create(&co, &context, &error) != GLAY_OK) {
    die(path, error.message);
  }
  memset(&env, 0, sizeof env);
  env.version = 1;
  env.viewport_width = vw;
  env.viewport_height = vh;
  r = glay_context_layout(context, &env, &result, &error);

  printf("{\"case\": ");
  json_string(file, name_len);
  if (r != GLAY_OK) {
    /* A failure of the reporting form is not a refusal: say what it was, and fail the run (the check fails). */
    fprintf(stderr, "answers: %s: layout failed: %s (%s)\n", path, error.message ? error.message : "",
        error.field ? error.field : "");
    exit(1);
  }
  if (rs.len) {
    printf(", \"refused\": ");
    json_string(rs.text, rs.len);
  } else {
    /* Every element with an id, in document order: a preorder walk of the document. */
    GMARK_Tree_Node * n = gmark_tree_document_root(markup);
    bool first = true;
    place_all(glay_layout_result_fragment(result), &placed);
    printf(", \"icb\": [%d, %d], \"boxes\": [", glay_unit_to_raw(vw), glay_unit_to_raw(vh));
    while (n) {
      GMARK_Tree_Attribute id;
      GMARK_Tree_Node * next;
      if (gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(n, NULL, "id", &id)) {
        const Placed * p = NULL;
        for (size_t i = 0; i < placed.count; i++) {
          if (placed.items[i].node == (const void *)n) {
            p = &placed.items[i];
            break;
          }
        }
        printf("%s[", first ? "" : ", ");
        json_string(id.value, id.value_length);
        printf(", %d, %d, %d, %d]", p ? p->x : 0, p ? p->y : 0, p ? p->w : 0, p ? p->h : 0);
        first = false;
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
    printf("]");
  }
  printf("}\n");

  glay_layout_result_unref(result);
  glay_context_destroy(context);
  glay_markup_tree_destroy(adapter);
  gmark_cssom_markup_binding_free(binding);
  gmark_cssom_document_release(doc);
  gmark_css_markup_adapter_free(css);
  gmark_css_registry_free(registry);
  gmark_tree_document_free(markup);
  free(placed.items);
  free(rs.text);
  free(html);
}

static GLAY_Unit css_px(const char * text) {
  char * end = NULL;
  long v = strtol(text, &end, 10);
  GLAY_Unit u;
  bool clamped = false;
  if (!end || *end || v <= 0 || v > 100000 || !glay_unit_from_px((double)v, &u, &clamped) || clamped) {
    die("a viewport size is a positive whole number of CSS px", text);
  }
  return u;
}

int main(int argc, char ** argv) {
  DIR * d;
  struct dirent * e;
  char ** names = NULL;
  size_t count = 0;
  GLAY_Unit vw, vh;
  if (argc != 2 && argc != 4) {
    fprintf(stderr, "usage: answers CASES_DIR [WIDTH HEIGHT]\n");
    return 2;
  }
  vw = css_px(argc == 4 ? argv[2] : "1280");
  vh = css_px(argc == 4 ? argv[3] : "800");
  if (!(d = opendir(argv[1]))) {
    die(argv[1], strerror(errno));
  }
  while ((e = readdir(d))) {
    size_t n = strlen(e->d_name);
    if (n > 5 && strcmp(e->d_name + n - 5, ".html") == 0) {
      names = (char **)xrealloc(names, sizeof *names * (count + 1));
      names[count] = (char *)xrealloc(NULL, n + 1);
      memcpy(names[count++], e->d_name, n + 1);
    }
  }
  closedir(d);
  if (!count) {
    die(argv[1], "no case");
  }
  qsort(names, count, sizeof *names, by_name);
  printf("#{\"unit\": 64}\n");
  for (size_t i = 0; i < count; i++) {
    answer(argv[1], names[i], vw, vh);
    free(names[i]);
  }
  free(names);
  if (fflush(stdout) != 0 || ferror(stdout)) {
    die("writing the answers", strerror(errno));
  }
  return 0;
}
