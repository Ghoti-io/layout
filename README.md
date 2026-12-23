# Ghoti.io Layout

Work out where everything on a web page goes. You give it an HTML document with
its styles and the size of the window. It gives you back every box on the page,
with its position and size, following the rules of CSS.

It opens no window, draws nothing and fetches nothing. That makes it useful on its
own when you only need the numbers, and it can sit under any renderer.

It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

**Contents:** [Which layout library do I want?](#which-layout-library-do-i-want) · [A first look](#a-first-look) · [Get it](#get-it) · [What's in the box](#whats-in-the-box) · [Adding text](#adding-text) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Layout](#working-on-layout)

## Which layout library do I want?

Three libraries turn text and pages into something you can draw. Each builds on
the one before it, so take only as many as you need:

1. [**Layout Inline**](https://github.com/Ghoti-io/layout-inline) sets paragraphs:
   text in, positioned glyphs out. It needs no HTML or CSS.
2. **Layout** (this one) arranges whole pages: a styled HTML document in,
   positioned boxes out. It uses Layout Inline for the text.
3. [**Layout Paint**](https://github.com/Ghoti-io/layout-paint) turns a page from
   Layout into a list of things to draw.

The HTML and the CSS are read by [Markup](https://github.com/Ghoti-io/markup),
which comes before all three.

## A first look

This program, `boxes.c`, lays out a page with a 200 pixel sidebar and prints each
box. The first half is Markup reading the page. The second half is Layout.

```c
#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <stdio.h>
#include <string.h>

// Print each element's box. In left-to-right, top-to-bottom text, "inline" is
// across the page and "block" is down it.
static void print_boxes(const GLAY_Fragment * fragment, double x, double y) {
  const GLAY_Box * box = glay_fragment_box(fragment);
  const GMARK_Tree_Node * node = box ? glay_box_node(box) : NULL;
  if (node) {
    GLAY_LogicalSize size = glay_fragment_size(fragment);
    printf("%-5s x=%-3g y=%-3g %g by %g\n", gmark_tree_element_local_name(node),
        x, y, glay_unit_to_px(size.inline_size),
        glay_unit_to_px(size.block_size));
  }
  for (size_t i = 0; i < glay_fragment_child_count(fragment); i++) {
    GLAY_LogicalOffset at = glay_fragment_child_offset(fragment, i);
    print_boxes(glay_fragment_child(fragment, i),
        x + glay_unit_to_px(at.inline_offset),
        y + glay_unit_to_px(at.block_offset));
  }
}

int main(void) {
  const char * html =
      "<!DOCTYPE html><style>"
      "body { margin: 0; display: grid; gap: 20px;"
      "       grid-template-columns: 200px 1fr }"
      "nav { height: 300px }"
      "</style><body><nav></nav><main></main>";

  GMARK_Tree_Document * page = NULL;
  GMARK_CSS_Registry * registry = NULL;
  GMARK_CSS_Markup_Adapter * elements = NULL;
  GMARK_CSSOM_Document * styles = NULL;
  GMARK_CSSOM_Markup_Binding * sheets = NULL;
  GLAY_MarkupTree * tree = NULL;
  GLAY_Context * layout = NULL;
  GLAY_LayoutResult * result = NULL;
  GLAY_Error err = {0};
  int status = 1;

  // 1. Markup reads the page and works out its styles.
  if (gmark_html_parse(html, strlen(html), NULL, &page, NULL) != GMARK_HTML_OK
      || gmark_css_registry_new(NULL, &registry) != GMARK_CSS_OK
      || gmark_css_markup_adapter_new(page, NULL, &elements) != GMARK_CSS_OK) {
    goto done;
  }
  GMARK_CSS_Selector_Match_Options match =
      gmark_css_markup_match_options(elements);
  GMARK_CSS_Environment media = gmark_css_environment_default();
  GMARK_CSSOM_Config config = gmark_cssom_config_default();
  config.registry = registry;
  config.element_interface = gmark_css_markup_interface(elements);
  config.match_options = &match;
  config.tree_version = gmark_cssom_markup_tree_version;
  config.tree_version_user = page;
  config.environment = &media;
  if (gmark_cssom_document_new(&config, &styles) != GMARK_CSS_OK
      || gmark_cssom_document_register_html_ua_sheet(
             styles, GMARK_CSS_HTML_UA_STANDARD, NULL, NULL) != GMARK_CSS_OK
      || gmark_cssom_markup_binding_new(styles,
             gmark_cssom_document_scope(styles), page, NULL, &sheets)
          != GMARK_CSS_OK
      || gmark_cssom_markup_sync(sheets, NULL) != GMARK_CSS_OK) {
    goto done;
  }

  // 2. Layout places the boxes in a window of 800 by 600.
  GLAY_MarkupTreeOptions tree_options = glay_markup_tree_options_default();
  tree_options.document = styles;
  tree_options.tree = page;
  if (glay_markup_tree_create(&tree_options, &tree, &err) != GLAY_OK) {
    goto done;
  }
  GLAY_ContextOptions options = glay_context_options_default();
  options.tree = glay_markup_tree_interface(tree);
  options.registry = registry;
  GLAY_Environment window = {0};
  window.viewport_width = glay_unit_from_px_int(800, NULL);
  window.viewport_height = glay_unit_from_px_int(600, NULL);
  if (glay_context_create(&options, &layout, &err) != GLAY_OK
      || glay_context_layout(layout, &window, &result, &err) != GLAY_OK) {
    goto done;
  }

  print_boxes(glay_layout_result_fragment(result), 0, 0);
  status = 0;

done:
  if (status) {
    fprintf(stderr, "failed: %s (%s)\n", err.message ? err.message : "styles",
        err.field ? err.field : "");
  }
  glay_layout_result_unref(result);
  glay_context_destroy(layout);
  glay_markup_tree_destroy(tree);
  gmark_cssom_markup_binding_free(sheets);
  gmark_cssom_document_release(styles);
  gmark_css_markup_adapter_free(elements);
  gmark_css_registry_free(registry);
  gmark_tree_document_free(page);
  return status;
}
```

```
html  x=0   y=0   800 by 300
body  x=0   y=0   800 by 300
nav   x=0   y=0   200 by 300
main  x=220 y=0   580 by 300
```

The grid gave `main` what was left of the 800 pixels after the sidebar and the gap.
Change the window's width and call `glay_context_layout()` again to see it move.

## Get it

Layout comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries, then compile your program with:

```bash
cc -o boxes boxes.c $(pkg-config --cflags --libs ghoti.io-layout-0)
```

The suite's "Use a library in your program" section covers the setup this
command needs.

## What's in the box

`#include <ghoti.io/layout/layout.h>` brings in everything.

| I want to... | Header | Start with |
| --- | --- | --- |
| Lay out a document from Markup | [`markup_tree.h`](include/ghoti.io/layout/markup_tree.h) | `glay_markup_tree_create()` |
| Run a layout | [`context.h`](include/ghoti.io/layout/context.h) | `glay_context_create()`, `glay_context_layout()` |
| Say that the page changed | [`context.h`](include/ghoti.io/layout/context.h) | `glay_context_changed()` |
| Read positions and sizes | [`fragment.h`](include/ghoti.io/layout/fragment.h) | `glay_fragment_child()`, `glay_fragment_size()` |
| Find the element a box came from | [`box.h`](include/ghoti.io/layout/box.h) | `glay_box_node()` |
| Work with lengths | [`unit.h`](include/ghoti.io/layout/unit.h) | `glay_unit_from_px_int()`, `glay_unit_to_px()` |
| Draw the result with your own renderer | [`paint.h`](include/ghoti.io/layout/paint.h) | `glay_context_paint_list()` |
| Read the glyphs of the text | [`paint_text.h`](include/ghoti.io/layout/paint_text.h) | `glay_text_run()` |
| Give `getComputedStyle()` real sizes | [`cssom.h`](include/ghoti.io/layout/cssom.h) | `glay_cssom_create()` |
| Cap the work a page may cause | [`limits.h`](include/ghoti.io/layout/limits.h) | `GLAY_Limits` |
| Lay out a tree that is not from Markup | [`styled.h`](include/ghoti.io/layout/styled.h) | `GLAY_StyledTree` |

## Adding text

The page above has no text, because text needs fonts and Layout never looks for them
itself. You supply a function that picks a font for each request. This one always
answers with the same font:

```c
#include <ghoti.io/font/font.h>
#include <ghoti.io/layout/layout.h>

GLAY_Result pick_font(void * user, const GFNT_FontQuery * query,
    GLAY_FontMatch * out, GLAY_Error * error) {
  (void)query;  // the family, weight, style and so on that the page asked for
  (void)error;
  out->faces = user;
  out->variations = NULL;
  out->count = 1;
  return GLAY_OK;
}
```

Load a font with [Font](https://github.com/Ghoti-io/font), keep it in a
`const GFNT_Face * face`, and set this up before `glay_context_create()`:

```c
GLAY_Fonts fonts = {0};
fonts.size = sizeof fonts;
fonts.match = pick_font;
fonts.user = &face;
options.fonts = &fonts;
```

Font can also search a set of fonts the way a browser does. See
`gfnt_fontset_match()` in that library.

## Good to know

- **An unsupported feature fails the layout by name.** The error's `field` says which
  one. To lay out the rest of the page anyway, set `strict` to false and give a
  `refused` function, which is told about each one.
- **`div` is not a block by itself.** The rule that makes it one is in the standard HTML
  style sheet. The program above turns that on with
  `gmark_cssom_document_register_html_ua_sheet()`.
- **Report every change.** The context remembers earlier work, so after you edit the page or
  its styles, call `glay_context_changed()` before the next layout.
- **Directions are logical.** Offsets and sizes are "inline" (along a line of text) and
  "block" (across lines). For a page that uses vertical or right-to-left text, turn them
  into x and y with `glay_logical_to_physical()`.
- **Positions are relative to the parent.** Add them up as you go down, as
  `print_boxes()` does.
- **Lengths are `GLAY_Unit`,** which counts 64ths of a pixel, the same on every machine.
- **Threads:** use a context from one thread at a time.

## Learn more

- [Design](documentation/design.md) explains each part of the engine, with the CSS rules it follows.
- [Property ledger](documentation/property-ledger.md) lists every CSS property and
  whether it is built.

For the full reference, run `make docs` and open `docs/html/index.html`.

## Platforms and status

Layout has not had its first release, so its API can still change.

| Area | State |
| --- | --- |
| Blocks, inline text, lists and generated content | Built |
| Flexbox, grid and subgrid | Built |
| Positioning, sticky boxes and anchor positioning | Built |
| Floats and `shape-outside` | Built |
| Tables | Built |
| Vertical and right-to-left text, ruby | Built |
| Container queries | Built |
| Math (MathML Core) and framesets | Built |
| Multi-column layout | `column-fill: auto` is built; balanced columns, `column-span` and nested containers that divide are not |
| Pages for printing | Not built. `glay_context_layout_page()` exists, but refuses |
| Regions | Named flows through region chains; not regions that break themselves or have columns |
| Page floats and footnotes | Not built |

| Platform | State |
| --- | --- |
| Linux | The main platform, tested with every change |
| Windows | Built with MinGW and tested under Wine, less often than Linux |
| macOS | Has build support, but no confirmed test results |

## Working on Layout

Layout needs [CUtil](https://github.com/Ghoti-io/cutil) (memory),
[Markup](https://github.com/Ghoti-io/markup) (documents and styles),
[Layout Inline](https://github.com/Ghoti-io/layout-inline) (lines of text),
[Font](https://github.com/Ghoti-io/font) (font files) and
[Math](https://github.com/Ghoti-io/math) (arithmetic that gives the same answer
everywhere). The suite installs them for you. The tests also need
[GoogleTest](https://github.com/google/googletest), and the fuzzer needs Clang.

The tests use fonts and reference data that are downloaded once. From the directory
that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
for fetch in fonts math-fonts cldr math; do libs/layout/tools/$fetch/fetch.sh; done
make -C libs/layout test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests |
| `make test-asan` | Runs them with memory and undefined-behavior checks |
| `make corpus-cases CASES='grid-*'` | Compares only the matching pages with the recorded answers |
| `make ledger` | Writes the property ledger again |
| `make fuzz` | Builds and runs the fuzzer |
| `make help` | Lists everything else |

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

The quotation marks for each language come from Unicode CLDR, under the Unicode
License v3. [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) carries its notice.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
