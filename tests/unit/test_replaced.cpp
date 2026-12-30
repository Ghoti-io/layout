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

// Replaced elements and aspect-ratio (design.md §12, step 3.4): CSS 2 §10.3.2, §10.6.2 and §10.4's constraint table, the
// default object size, CSS Sizing 4's aspect-ratio, contain-fit sizing and the ratio transfers, image-orientation,
// image-resolution, frame-sizing and appearance, images in generated content and markers, and the HTML Standard's
// rendering rules (align, center, marquee, an image that represents text). Text is set in Ahem (ascent 0.8em, descent
// 0.2em, every glyph a 1em square), so every expected length is worked by hand from the section it names.
//
// The caller's measurements are written into the page: an element with a `data-m` attribute is replaced, and an image's
// URL is the same description. Words, space-separated in an attribute and `_`-separated in a URL: `wN` and `hN` the
// natural width and height in px, `rA:B` the natural ratio, `swap` an orientation that turns it a quarter, `raster`,
// `resN` its own resolution in dppx, `baseN` a baseline, `devolve` a widget `appearance: none` devolves, `frameWxH` an
// embedded document's internal size, and `bad` an image that failed to load.

#include "test_helpers.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace {

// Parse a description into `out`; false for `bad`.
bool describe(const std::string & text, GLAY_Replaced * out) {
  bool c = false;
  std::string s = text;
  std::replace(s.begin(), s.end(), '_', ' ');
  size_t slash = s.rfind('/');
  if (slash != std::string::npos) {
    s = s.substr(slash + 1);
  }
  std::memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  out->version = 1;
  size_t i = 0;
  while (i < s.size()) {
    size_t j = s.find(' ', i);
    std::string w = s.substr(i, j == std::string::npos ? std::string::npos : j - i);
    i = j == std::string::npos ? s.size() : j + 1;
    double a = 0, b = 0;
    if (w == "bad") {
      return false;
    } else if (w == "swap") {
      out->orientation_swaps = true;
    } else if (w == "raster") {
      out->raster = true;
    } else if (w == "devolve") {
      out->devolvable = true;
    } else if (std::sscanf(w.c_str(), "frame%lfx%lf", &a, &b) == 2) {
      out->has_frame_size = true;
      out->frame_width = glay_unit_from_raw(static_cast<int64_t>(a * 64), &c);
      out->frame_height = glay_unit_from_raw(static_cast<int64_t>(b * 64), &c);
    } else if (std::sscanf(w.c_str(), "res%lf", &a) == 1) {
      out->has_resolution = true;
      out->resolution = a;
    } else if (std::sscanf(w.c_str(), "base%lf", &a) == 1) {
      out->has_baseline = true;
      out->baseline = glay_unit_from_raw(static_cast<int64_t>(a * 64), &c);
    } else if (std::sscanf(w.c_str(), "r%lf:%lf", &a, &b) == 2) {
      out->has_natural_ratio = true;
      out->ratio_width = a;
      out->ratio_height = b;
    } else if (std::sscanf(w.c_str(), "w%lf", &a) == 1) {
      out->has_natural_width = true;
      out->natural_width = glay_unit_from_raw(static_cast<int64_t>(a * 64), &c);
    } else if (std::sscanf(w.c_str(), "h%lf", &a) == 1) {
      out->has_natural_height = true;
      out->natural_height = glay_unit_from_raw(static_cast<int64_t>(a * 64), &c);
    }
  }
  return true;
}

struct Caller {
  int images = 0;              // how many times the image callback was asked
  std::string alt;             // an img with this `alt` represents its text
};

GLAY_Result on_replaced(void *, const GMARK_Tree_Node * element, bool * is_replaced, GLAY_Replaced * out, GLAY_Error *) {
  GMARK_Tree_Attribute at;
  *is_replaced = false;
  if (!gmark_tree_element_get_attribute(element, nullptr, "data-m", &at)) {
    return GLAY_OK;
  }
  GLAY_Replaced r;
  describe(std::string(at.value, at.value_length), &r);
  size_t size = out->size;
  std::memcpy(out, &r, std::min(size, sizeof r));
  out->size = size;
  *is_replaced = true;
  return GLAY_OK;
}

GLAY_Result on_image(void * user, const GMARK_Tree_Node *, GLAY_Pseudo, const GMARK_CSS_Value * image, bool * valid,
    GLAY_Replaced * out, GLAY_Error *) {
  static_cast<Caller *>(user)->images++;
  GLAY_Replaced r;
  std::string text = image->kind == GMARK_CSS_VAL_URL && image->text.data ? std::string(image->text.data, image->text.length) : "";
  *valid = describe(text, &r);
  size_t size = out->size;
  std::memcpy(out, &r, std::min(size, sizeof r));
  out->size = size;
  return GLAY_OK;
}

GLAY_Result on_html(void * user, const GMARK_Tree_Node * element, GLAY_HtmlRendering * out, GLAY_Error *) {
  const Caller * k = static_cast<const Caller *>(user);
  GMARK_Tree_Attribute at;
  if (!k->alt.empty() && gmark_tree_element_get_attribute(element, nullptr, "alt", &at) &&
      std::string(at.value, at.value_length) == k->alt) {
    out->represents_text = true;
    out->text = k->alt.data();
    out->text_length = k->alt.size();
  }
  return GLAY_OK;
}

// A page whose styled tree measures replaced content and images from the descriptions above.
struct RPage {
  Page p;
  Caller caller;
  GLAY_MarkupTree * adapter = nullptr;
  explicit RPage(const std::string & body, const std::string & sheet = "", const std::string & alt = "") : p(body, sheet) {
    caller.alt = alt;
    GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
    o.document = p.doc;
    o.tree = p.markup;
    o.registry = registry();
    o.replaced = on_replaced;
    o.image = on_image;
    o.image_user = &caller;
    o.html_rendering = on_html;
    o.html_rendering_user = &caller;
    EXPECT_EQ(glay_markup_tree_create(&o, &adapter, nullptr), GLAY_OK);
    p.tree = glay_markup_tree_interface(adapter);
  }
  ~RPage() {
    glay_markup_tree_destroy(adapter);
  }
  GMARK_Tree_Node * el(const char * s) const {
    return p.el(s);
  }
};

// Every fragment that has a box, by its node and pseudo-element, in tree order; and each one's baselines.
struct Laid {
  std::map<std::pair<const void *, int>, std::vector<Rect>> rects;
  std::map<std::pair<const void *, int>, GLAY_Baselines> baselines;
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  Laid(Laid && o) noexcept : rects(std::move(o.rects)), baselines(std::move(o.baselines)), result(o.result) {
    o.result = nullptr;
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  // The `i`th fragment of the node's (or its pseudo-element's) boxes, in tree order; {0, 0, 0, 0} when there is none.
  Rect at(const void * n, int pseudo = GLAY_PSEUDO_NONE, size_t i = 0) const {
    auto it = rects.find({n, pseudo});
    if (it == rects.end() || it->second.size() <= i) {
      return Rect{0, 0, 0, 0};
    }
    return it->second[i];
  }
  size_t count(const void * n, int pseudo = GLAY_PSEUDO_NONE) const {
    auto it = rects.find({n, pseudo});
    return it == rects.end() ? 0 : it->second.size();
  }
  int32_t baseline(const void * n) const {
    auto it = baselines.find({n, GLAY_PSEUDO_NONE});
    if (it == baselines.end() || !it->second.has_first) {
      return -1;
    }
    return glay_unit_to_raw(it->second.first);
  }
};

void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, Laid & out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  GLAY_LogicalSize own = glay_fragment_size(f);
  bool horizontal = glay_flow_inline_is_horizontal(flow);
  GLAY_Unit pw = horizontal ? own.inline_size : own.block_size;
  GLAY_Unit ph = horizontal ? own.block_size : own.inline_size;
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalRect lr{};
    lr.offset = glay_fragment_child_offset(f, i);
    lr.size = glay_fragment_size_in(k, flow);
    GLAY_PhysicalRect pr{};
    bool c = false;
    EXPECT_EQ(glay_logical_to_physical(flow, pw, ph, &lr, &pr, &c), GLAY_OK);
    Rect r{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) && !glay_box_anonymous(b)) {
      std::pair<const void *, int> key{glay_box_node(b), glay_box_pseudo(b)};
      out.rects[key].push_back(r);
      if (out.baselines.find(key) == out.baselines.end()) {
        out.baselines[key] = glay_fragment_baselines(k);
      }
    }
    collect(k, r.x, r.y, out);
  }
}

void lay(Laid & out, Context & cx, const GLAY_Environment & env = viewport()) {
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(cx.c, &env, &out.result, &e);
  ASSERT_EQ(r, GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (r == GLAY_OK) {
    collect(glay_layout_result_fragment(out.result), 0, 0, out);
  }
}

const std::string kBase = "body{font:20px/1 Ahem} .b{display:block}";

struct Case {
  const char * attrs; // the img's attributes
  const char * style; // its declarations
  Rect want;          // its border box
};

// Each case is an img (display: block, at the body's top-left) with the attributes and style given.
void run_cases(const Case * cases, size_t n, const std::string & wrap_open = "", const std::string & wrap_close = "",
    const std::string & extra = "") {
  for (size_t i = 0; i < n; i++) {
    const Case & k = cases[i];
    RPage p(wrap_open + "<img id=i " + k.attrs + ">" + wrap_close, kBase + " #i{display:block;" + k.style + "} " + extra);
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), k.want) << k.attrs << " {" << k.style << "}";
  }
}

} // namespace

// A root whose `content` is one image is that image: as wide as the image is, not stretched across the initial containing
// block, since "`normal` behaves as `start`" for a replaced box (CSS Box Alignment 3, 6.1).
TEST(Replaced, ARootReplacedByItsContentIsAsWideAsTheImage) {
  RPage p("text", ":root{content:url(w40_h30);border:5px solid;padding:3px;margin:11px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("html")), R(11, 11, 56, 46));
}

// A stretch height counts a block margin as zero where it could collapse with the containing block's (CSS Sizing 3,
// "Stretch-fit Sizing"), where the box is placed and in what it contributes to a box that shrinks to fit.
TEST(Replaced, AStretchHeightAndMarginsThatCouldCollapse) {
  const struct {
    const char * parent, * more;
    double w, h;
  } cases[] = {{"", "", 200, 100}, {"padding-top:5px", "", 180, 90}, {"border-bottom:5px solid", "", 186, 93},
      {"display:flow-root", "", 166, 83}, {"", "display:inline", 166, 83}, {"", "width:contain;height:contain", 200, 100}, {"", "writing-mode:vertical-lr", 200, 100}};
  for (const auto & k : cases) {
    RPage p("<div id=f><div id=p><img id=i data-m='w40 h20 r2:1'></div></div>",
        kBase + " #f{float:left} #p{height:100px;" + k.parent + "} #i{display:block;margin:10px 0 7px;height:stretch;" + k.more + "}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")).w, px(k.w)) << k.parent << " / " << k.more;
    EXPECT_EQ(l.at(p.el("#i")).h, px(k.h)) << k.parent << " / " << k.more;
    EXPECT_EQ(l.at(p.el("#f")).w, px(k.w)) << k.parent << " / " << k.more;
  }
}

// An item stretched in both axes of a grid of fixed rows: its ratio gives its column width, as in both browsers.
TEST(Replaced, AGridColumnIsAsWideAsAStretchedRowMakesItsImage) {
  const struct {
    const char * rows;
    double w, h;
  } cases[] = {{"20px", 20, 20}, {"minmax(auto,0)", 0, 0}};
  for (const auto & k : cases) {
    RPage p("<div id=g><img id=i data-m='w100 h100 r1:1'></div>",
        kBase + " #g{display:inline-grid;grid-template-rows:" + k.rows + "} #i{align-self:stretch;justify-self:stretch}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")).w, px(k.w)) << k.rows;
    EXPECT_EQ(l.at(p.el("#i")).h, px(k.h)) << k.rows;
  }
}

// ---- CSS 2 §10.3.2 and §10.6.2, and the default object size ----

// A block-level replaced element in a 1280px-wide body: the used size from the natural size, the ratio and the specified
// sizes, each case worked from the paragraph named.
TEST(Replaced, NaturalSizesAndTheRatio) {
  static const Case cases[] = {
      // Both auto with a natural size: the natural size (§10.3.2 ¶3, §10.6.2 ¶2).
      {"data-m='w40 h20 r2:1'", "", R(0, 0, 40, 20)},
      // A width: the height through the ratio (§10.6.2 ¶3); a height: the width through it (§10.3.2 ¶4).
      {"data-m='w40 h20 r2:1'", "width:80px", R(0, 0, 80, 40)},
      {"data-m='w40 h20 r2:1'", "height:10px", R(0, 0, 20, 10)},
      {"data-m='w40 h20 r2:1'", "width:80px;height:10px", R(0, 0, 80, 10)},
      // A width alone and no ratio: the height is the default object size's, 150px (CSS Images 3, 5.2).
      {"data-m='w40'", "", R(0, 0, 40, 150)},
      {"data-m='h30'", "", R(0, 0, 300, 30)},
      // Nothing: the default object size, 300x150 (§10.3.2 ¶6, §10.6.2 ¶5).
      {"data-m=''", "", R(0, 0, 300, 150)},
      // A ratio alone, and a definite containing block: the stretch-fit width, the height through the ratio (§10.3.2 ¶5).
      {"data-m='r2:1'", "", R(0, 0, 1280, 640)},
      {"data-m='r2:1'", "width:100px", R(0, 0, 100, 50)},
      {"data-m='r2:1'", "height:100px", R(0, 0, 200, 100)},
      // Padding and border are outside the content box the ratio sizes.
      {"data-m='w40 h20 r2:1'", "width:80px;padding:5px;border:1px solid", R(0, 0, 92, 52)},
      // A percentage width of the 1280px body.
      {"data-m='w40 h20 r2:1'", "width:10%", R(0, 0, 128, 64)},
      // Natural zero sizes.
      {"data-m='w0 h0'", "", R(0, 0, 0, 0)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// §10.4's constraint table, for a replaced element with a ratio whose width and height are both auto.
TEST(Replaced, TheConstraintTable) {
  static const Case cases[] = {
      // w > max-width: (max-width, max(min-height, max-width/r)).
      {"data-m='w40 h20 r2:1'", "max-width:30px", R(0, 0, 30, 15)},
      // w < min-width: (min-width, min(max-height, min-width/r)).
      {"data-m='w40 h20 r2:1'", "min-width:60px", R(0, 0, 60, 30)},
      // h > max-height: (max(min-width, max-height*r), max-height).
      {"data-m='w40 h20 r2:1'", "max-height:10px", R(0, 0, 20, 10)},
      // h < min-height: (min(max-width, min-height*r), min-height).
      {"data-m='w40 h20 r2:1'", "min-height:30px", R(0, 0, 60, 30)},
      // (w > max-width) and (h < min-height): (max-width, min-height), the ratio given up.
      {"data-m='w40 h20 r2:1'", "max-width:30px;min-height:30px", R(0, 0, 30, 30)},
      // (w > max-width) and (h > max-height), (max-width/w <= max-height/h): (max(min-width, max-height*w/h), max-height).
      {"data-m='w40 h20 r2:1'", "max-width:30px;max-height:5px", R(0, 0, 10, 5)},
      // (w < min-width) and (h < min-height), (min-width/w <= min-height/h): (min-width, min(max-height, ...)) no:
      // min-height/h (2) > min-width/w (1.25): (min(max-width, min-height*w/h), min-height).
      {"data-m='w40 h20 r2:1'", "min-width:50px;min-height:40px", R(0, 0, 80, 40)},
      // Neither limit violated: the natural size.
      {"data-m='w40 h20 r2:1'", "min-width:10px;max-width:100px", R(0, 0, 40, 20)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// ---- aspect-ratio (CSS Sizing 4, 5) ----

TEST(AspectRatio, OnAReplacedElement) {
  static const Case cases[] = {
      // A <ratio> alone replaces the natural ratio: the width is natural, the height through 1/1.
      {"data-m='w40 h20 r2:1'", "aspect-ratio:1", R(0, 0, 40, 40)},
      // auto && <ratio>: the natural ratio, which the image has.
      {"data-m='w40 h20 r2:1'", "aspect-ratio:auto 1", R(0, 0, 40, 20)},
      // ...and the <ratio> where it has none.
      {"data-m='w40'", "aspect-ratio:auto 4/1", R(0, 0, 40, 10)},
      // A ratio and no natural size: stretch-fit, through the ratio.
      {"data-m=''", "aspect-ratio:4", R(0, 0, 1280, 320)},
      // A degenerate ratio behaves as auto.
      {"data-m='w40 h20 r2:1'", "aspect-ratio:0/1", R(0, 0, 40, 20)},
      // A <ratio> alone under border-box sizing is the border box's: 40 wide, 40 tall with its 10px of padding.
      {"data-m='w40 h20 r2:1'", "aspect-ratio:1;box-sizing:border-box;padding:5px;width:40px", R(0, 0, 40, 40)},
      // ...and auto && <ratio> the content box's: 30x15 inside it.
      {"data-m='w40 h20 r2:1'", "aspect-ratio:auto 1;box-sizing:border-box;padding:5px;width:40px", R(0, 0, 40, 25)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// A non-replaced box: the ratio-dependent axis takes its size from the other through the ratio.
TEST(AspectRatio, OnANonReplacedBox) {
  struct K {
    const char * style;
    const char * content;
    Rect want;
  } cases[] = {
      // A block's width is its stretch-fit size; its height follows through the ratio (5.2).
      {"width:100px;aspect-ratio:2", "", R(0, 0, 100, 50)},
      {"aspect-ratio:16/9", "", R(0, 0, 1280, 720)},
      // A definite height and an automatic width: the width through the ratio (5.1), not the stretch-fit size.
      {"height:30px;aspect-ratio:2", "", R(0, 0, 60, 30)},
      // Its automatic minimum is its content's size: two 20px lines (5.3)...
      {"width:20px;aspect-ratio:2", "XX XX", R(0, 0, 20, 40)},
      // ...capped by its max...
      {"width:20px;aspect-ratio:2;max-height:25px", "XX XX", R(0, 0, 20, 25)},
      // ...and not at all when its min is not auto, or it clips its overflow.
      {"width:20px;aspect-ratio:2;min-height:0", "XX XX", R(0, 0, 20, 10)},
      // A min-height above the ratio's.
      {"width:100px;aspect-ratio:2;min-height:80px", "", R(0, 0, 100, 80)},
      // A <ratio> alone under border-box sizing is the border box's; auto && <ratio> the content box's.
      {"width:100px;aspect-ratio:2;box-sizing:border-box;padding:10px", "", R(0, 0, 100, 50)},
      {"width:100px;aspect-ratio:auto 2;box-sizing:border-box;padding:10px", "", R(0, 0, 100, 60)},
      // A definite height wins over the ratio.
      {"width:100px;height:10px;aspect-ratio:2", "", R(0, 0, 100, 10)},
      // A degenerate ratio is auto: an empty block is 0 tall.
      {"width:100px;aspect-ratio:1/0", "", R(0, 0, 100, 0)},
  };
  for (const K & k : cases) {
    RPage p(std::string("<div id=a>") + k.content + "</div>", kBase + " #a{" + k.style + "}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")), k.want) << k.style;
  }
}

// An inline-block's (shrink-to-fit) width from a definite height through the ratio, and its intrinsic contribution: a
// shrink-to-fit box around a ratio box of definite height is as wide as the ratio makes it.
TEST(AspectRatio, TheTransferInContributions) {
  RPage p("<div><span id=f><div id=a></div></span></div><div><span id=ib></span></div>",
      kBase + " #f{display:inline-block} #a{height:30px;aspect-ratio:2} #ib{display:inline-block;height:20px;aspect-ratio:3}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).w, px(60));
  EXPECT_EQ(l.at(p.el("#a")).h, px(30));
  EXPECT_EQ(l.at(p.el("#f")).w, px(60));
  EXPECT_EQ(l.at(p.el("#ib")).w, px(60));
  EXPECT_EQ(l.at(p.el("#ib")).h, px(20));
}

// A ratio alone contributes nothing to a shrink-to-fit width, held to its min (CSS Sizing 3, 5.2; the corpus's
// replaced-ratio-only-shrink-to-fit); beside text it then fills the width the text gave.
TEST(Replaced, ARatioAloneContributesNothingToShrinkToFit) {
  RPage p("<div><span id=a><img data-m='r2:1'></span></div><div><span id=b><img id=bi data-m='r2:1'>XXXX</span></div>"
          "<div><span id=m><img data-m='r2:1' style='min-width:30px'></span></div>",
      kBase + " span{display:inline-block} img{display:block}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).w, px(0));
  EXPECT_EQ(l.at(p.el("#m")).w, px(30));
  EXPECT_EQ(l.at(p.el("#bi")).w, l.at(p.el("#b")).w);
  EXPECT_LT(l.at(p.el("#b")).w, px(300));
}

// An atomic inline that clips its overflow has no content-based minimum: the ratio holds.
TEST(AspectRatio, AClippingBoxKeepsTheRatio) {
  RPage p("<div><span id=a>XX XX</span></div><div><span id=b>XX XX</span></div>",
      kBase + " #a,#b{display:inline-block;width:20px;aspect-ratio:2} #b{overflow:hidden}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#b")).h, px(10));
}

// A ratio box's height is definite: its margins do not collapse through it, and a child's percentage resolves.
TEST(AspectRatio, ItsHeightIsDefinite) {
  RPage p("<div id=a><div id=c></div></div><div id=b></div>",
      kBase + " #a{width:100px;aspect-ratio:4;margin:10px 0} #c{height:50%} #b{height:1px;margin-top:10px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 10, 100, 25));
  EXPECT_EQ(l.at(p.el("#c")).h, px(12.5));
  EXPECT_EQ(l.at(p.el("#b")).y, px(45));
}

// ---- contain-fit sizing (CSS Sizing 4, 7.1) ----

TEST(Contain, FitsTheRatioInsideTheContainingBlock) {
  // A 300x100 containing block: an image of ratio 2 fits at 200x100; a ratio-less one stretches.
  static const Case cases[] = {
      {"data-m='w40 h20 r2:1'", "width:contain;height:contain", R(0, 0, 200, 100)},
      {"data-m='w40 h20 r2:1'", "width:contain", R(0, 0, 200, 100)},
      {"data-m='w40 h20 r2:1'", "height:contain", R(0, 0, 200, 100)},
      {"data-m='w40 h20 r2:1'", "width:contain;height:contain;max-height:50px", R(0, 0, 100, 50)},
      {"data-m='w40'", "width:contain;height:contain", R(0, 0, 300, 100)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0], "<div id=cb>", "</div>", "#cb{width:300px;height:100px}");
}

TEST(Contain, OnANonReplacedBox) {
  struct K {
    const char * style;
    Rect want;
  } cases[] = {
      {"width:contain;aspect-ratio:1", R(0, 0, 100, 100)},
      {"width:contain;aspect-ratio:1;max-height:40px", R(0, 0, 40, 40)},
      {"width:contain;aspect-ratio:1/2", R(0, 0, 50, 100)},
      {"height:contain;aspect-ratio:4", R(0, 0, 300, 75)},
      {"height:contain;aspect-ratio:1", R(0, 0, 300, 100)},
      // Without a ratio, contain is stretch.
      {"width:contain;height:contain", R(0, 0, 300, 100)},
  };
  for (const K & k : cases) {
    RPage p("<div id=cb><div id=a></div></div>", kBase + " #cb{width:300px;height:100px} #a{" + k.style + "}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")), k.want) << k.style;
  }
}

// ---- image-orientation, image-resolution, object-view-box, frame-sizing ----

TEST(Replaced, ImageOrientationSwapsAQuarterTurn) {
  static const Case cases[] = {
      {"data-m='w40 h20 r2:1 swap'", "", R(0, 0, 20, 40)},
      {"data-m='w40 h20 r2:1 swap'", "image-orientation:none", R(0, 0, 40, 20)},
      {"data-m='w40 h20 r2:1 swap'", "width:10px", R(0, 0, 10, 20)},
      {"data-m='w40 h20 r2:1'", "image-orientation:none", R(0, 0, 40, 20)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

TEST(Replaced, ImageResolutionScalesARasterImage) {
  static const Case cases[] = {
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:2dppx", R(0, 0, 20, 10)},
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:192dpi", R(0, 0, 20, 10)},
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:0.5x", R(0, 0, 80, 40)},
      // A vector image is not scaled.
      {"data-m='w40 h20 r2:1'", "image-resolution:2dppx", R(0, 0, 40, 20)},
      // from-image: the image's own resolution, else the one given, else 1dppx.
      {"data-m='w40 h20 r2:1 raster res4'", "image-resolution:from-image 2dppx", R(0, 0, 10, 5)},
      {"data-m='w40 h20 r2:1 raster res4'", "image-resolution:from-image", R(0, 0, 10, 5)},
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:from-image 2dppx", R(0, 0, 20, 10)},
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:from-image", R(0, 0, 40, 20)},
      // The initial value is 1dppx: the image's own resolution is not used without from-image.
      {"data-m='w40 h20 r2:1 raster res4'", "", R(0, 0, 40, 20)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// image-resolution: snap (CSS Images 4, 6.1) rounds the resolution "to the nearest value that would map one image pixel
// to an integer number of device pixels", the environment's device pixel ratio of them to a CSS px: dpr / k for a whole
// k of at least 1, the nearer of the two around it, a tie to the larger. A changed ratio makes the boxes again.
TEST(Replaced, ImageResolutionSnapsToDevicePixels) {
  struct K {
    const char * attrs;
    const char * style;
    double dpr;
    Rect want;
  } cases[] = {
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:3dppx snap", 1, R(0, 0, 40, 20)},     // k 1/3: 1
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:3dppx snap", 2, R(0, 0, 20, 10)},     // k 2/3: 2
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:0.4dppx snap", 1, R(0, 0, 120, 60)},  // 1/2 or 1/3: 1/3
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:1.5dppx snap", 2, R(0, 0, 20, 10)},   // 2 or 1, a tie: 2
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:1dppx snap", 2.5, R(0, 0, 48, 24)},    // 1.25 or 5/6: 5/6
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:0.4dppx snap", 0, R(0, 0, 120, 60)},  // 0: a ratio of 1
      {"data-m='w40 h20 r2:1 raster'", "image-resolution:2dppx", 3, R(0, 0, 20, 10)},          // no snap
      {"data-m='w40 h20 r2:1 raster res4'", "image-resolution:from-image snap", 2, R(0, 0, 20, 10)}, // 4: 2
      {"data-m='w40 h20 r2:1'", "image-resolution:0.4dppx snap", 1, R(0, 0, 40, 20)},          // not raster
  };
  for (const K & k : cases) {
    const double ratio = k.dpr > 0 ? k.dpr : 1;
    const AtRatio at(ratio);
    RPage p(std::string("<img id=i ") + k.attrs + ">", kBase + " #i{display:block;" + k.style + "}");
    Context cx(p.p);
    Laid l;
    GLAY_Environment e = viewport();
    e.device_pixel_ratio = k.dpr;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, e));
    const Rect got = l.at(p.el("#i"));
    EXPECT_EQ(got.w, k.want.w * ratio) << k.style << " at " << k.dpr;
    EXPECT_EQ(got.h, k.want.h * ratio) << k.style << " at " << k.dpr;
  }
}

TEST(Replaced, FrameSizingTakesTheDocumentsSize) {
  static const Case cases[] = {
      {"data-m='frame100x50'", "", R(0, 0, 300, 150)},
      {"data-m='frame100x50'", "frame-sizing:content-height", R(0, 0, 300, 50)},
      {"data-m='frame100x50'", "frame-sizing:content-width", R(0, 0, 100, 150)},
      {"data-m='frame100x50'", "frame-sizing:content-block-size", R(0, 0, 300, 50)},
      {"data-m='frame100x50'", "frame-sizing:content-inline-size", R(0, 0, 100, 150)},
      {"data-m='frame100x50'", "frame-sizing:content-block-size;writing-mode:vertical-rl", R(0, 0, 100, 150)},
      // A document that did not opt in has no frame size: frame-sizing is ignored.
      {"data-m=''", "frame-sizing:content-height", R(0, 0, 300, 150)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// CSS Viewport 1, zoom: natural sizes, the default object size and a frame's size are multiplied by the effective zoom,
// as lengths are; a percentage is not ("the image and iframe will be twice as large as their default sizing").
TEST(Replaced, ZoomScalesTheNaturalAndDefaultSizes) {
  static const Case cases[] = {
      {"data-m='w40 h20 r2:1'", "zoom:2", R(0, 0, 80, 40)},
      {"data-m=''", "zoom:2", R(0, 0, 600, 300)},
      {"data-m='frame100x50'", "zoom:2;frame-sizing:content-height", R(0, 0, 600, 100)},
      {"data-m='w40 h20 r2:1'", "zoom:2;width:30px", R(0, 0, 60, 30)},
      {"data-m='w40 h20 r2:1'", "zoom:2;width:10%", R(0, 0, 128, 64)},
      {"data-m='w40 h20 r2:1'", "zoom:50%;padding:4px", R(0, 0, 24, 14)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// CSS Sizing 4, 7: calc-size() on a replaced element. An automatic basis is the size `auto` gives the axis, before its
// own min and max (the other axis then follows through the ratio as from any preferred size); `size` is in the
// property's box-sizing terms; a min's automatic basis is zero.
TEST(Replaced, CalcSizeAppliesToTheBasissSize) {
  static const Case cases[] = {
      {"data-m='w40 h20 r2:1'", "width:calc-size(auto, size * 2)", R(0, 0, 80, 40)},
      {"data-m='w40 h20 r2:1'", "height:calc-size(auto, size + 5px)", R(0, 0, 50, 25)},
      {"data-m='w40 h20 r2:1'", "width:calc-size(min-content, size + 10px)", R(0, 0, 50, 25)},
      {"data-m='w40 h20 r2:1'", "box-sizing:border-box;padding:5px;width:calc-size(auto, size * 2)", R(0, 0, 100, 55)},
      {"data-m='w40 h20 r2:1'", "width:10px;min-width:calc-size(auto, size + 20px)", R(0, 0, 20, 10)},
      {"data-m='w40 h20 r2:1'", "max-width:calc-size(30px, size - 10px)", R(0, 0, 20, 10)},
      {"data-m=''", "zoom:2;width:calc-size(auto, size - 100px)", R(0, 0, 400, 300)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// CSS Containment 2, 3.2: under size containment a replaced element is sized as having a natural width and height of
// zero and no natural ratio, which contain-intrinsic-width and -height replace (CSS Sizing 4, 5.2). With both sizes
// zero the default object size does not apply, and a width gives no height through a ratio it no longer has.
TEST(Replaced, SizeContainmentReplacesTheNaturalSize) {
  static const Case cases[] = {
      {"data-m='w40 h20 r2:1'", "contain:size", R(0, 0, 0, 0)},
      {"data-m='w40 h20 r2:1'", "contain:size;contain-intrinsic-size:30px 15px", R(0, 0, 30, 15)},
      {"data-m='w40 h20 r2:1'", "contain:size;width:80px", R(0, 0, 80, 0)},
      {"data-m='w40 h20 r2:1'", "contain:size;width:80px;contain-intrinsic-height:12px", R(0, 0, 80, 12)},
      {"data-m='w40 h20 r2:1'", "contain:strict;padding:2px", R(0, 0, 4, 4)},
      {"data-m='w40 h20 r2:1'", "content-visibility:hidden;contain-intrinsic-width:7px", R(0, 0, 7, 0)},
      // An `aspect-ratio` is the box's own, not its content's: it still gives the height.
      {"data-m='w40 h20 r2:1'", "contain:size;width:80px;aspect-ratio:4/1", R(0, 0, 80, 20)},
      // Layout and paint containment change no size.
      {"data-m='w40 h20 r2:1'", "contain:layout paint", R(0, 0, 40, 20)},
      // Inline-size containment: no natural inline size (its contain-intrinsic one) and no natural ratio, its natural
      // block size its content's (CSS Containment 2, 3.2.1; the ratio as both pinned browsers drop it).
      {"data-m='w40 h20 r2:1'", "contain:inline-size", R(0, 0, 0, 20)},
      {"data-m='w40 h20 r2:1'", "contain:inline-size;width:80px", R(0, 0, 80, 20)},
      {"data-m='w40 h20 r2:1'", "contain:inline-size;height:40px", R(0, 0, 0, 40)},
      {"data-m='w40 h20 r2:1'", "contain:inline-size;contain-intrinsic-width:30px", R(0, 0, 30, 20)},
      {"data-m='w40 h20 r2:1'", "container-type:inline-size", R(0, 0, 0, 20)},
      // `container-type: size` gives size containment (CSS Conditional 5, 5.1), here as anywhere.
      {"data-m='w40 h20 r2:1'", "container-type:size;contain-intrinsic-size:6px 5px", R(0, 0, 6, 5)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// object-view-box (CSS Images 5, 4): the view box, resolved against the natural size, is the natural size, and its ratio
// the natural ratio; without both a natural width and height it has no effect.
TEST(Replaced, ObjectViewBoxIsTheNaturalSize) {
  static const Case cases[] = {
      {"data-m='w40 h20 r2:1'", "object-view-box:inset(1px 2px)", R(0, 0, 36, 18)},
      {"data-m='w40 h20 r2:1'", "object-view-box:xywh(1px 2px 30px 10px)", R(0, 0, 30, 10)},
      {"data-m='w40 h20 r2:1'", "object-view-box:rect(1px 30px 10px auto)", R(0, 0, 30, 9)},
      {"data-m='w40 h20 r2:1'", "object-view-box:rect(auto auto auto auto)", R(0, 0, 40, 20)},
      {"data-m='w40 h20 r2:1'", "object-view-box:inset(10% calc(5% + 1px) 3px 4px round 2px)", R(0, 0, 33, 15)},
      {"data-m='w40 h20 r2:1'", "object-view-box:xywh(50% 0 50% 25%)", R(0, 0, 20, 5)},
      // The ratio is the view box's: a given width gives the height by it.
      {"data-m='w40 h20 r2:1'", "object-view-box:xywh(0 0 30px 10px);width:66px", R(0, 0, 66, 22)},
      // A view box of negative or no size has no effect.
      {"data-m='w40 h20 r2:1'", "object-view-box:inset(30px)", R(0, 0, 40, 20)},
      {"data-m='w40 h20 r2:1'", "object-view-box:inset(0 20px)", R(0, 0, 40, 20)},
      // No natural height: no effect.
      {"data-m='w40 r2:1'", "object-view-box:xywh(0 0 30px 10px);width:60px", R(0, 0, 60, 30)},
      // Under size containment there is no natural size for it to crop.
      {"data-m='w40 h20 r2:1'", "object-view-box:inset(1px);contain:size;contain-intrinsic-size:7px 3px", R(0, 0, 7, 3)},
  };
  run_cases(cases, sizeof cases / sizeof cases[0]);
}

// A replaced element's transform extends its parent's scrollable overflow as any box's does. #i's border box is 50 by 30
// and its content box starts at (5, 5): scale(3) about that maps it to x -10 to 140 and y -10 to 80.
TEST(Replaced, ATransformExtendsItsParentsScrollableOverflow) {
  RPage p("<div id=a><img id=i data-m='w40 h20 r2:1'></div>",
      kBase + " #a{width:100px;height:50px;overflow:hidden} #i{display:block;padding:5px;transform-box:content-box;"
              "transform-origin:0 0;scale:3}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 50, 30)); // its layout is unchanged
  const GLAY_Fragment * a = nullptr;
  for (const GLAY_Fragment * f = glay_layout_result_fragment(l.result); f && !a;) {
    const GLAY_Fragment * next = nullptr;
    for (size_t i = 0; i < glay_fragment_child_count(f) && !a; i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      if (glay_fragment_box(k) && glay_box_node(glay_fragment_box(k)) == p.el("#a")) {
        a = k;
      }
      else if (!next) {
        next = k;
      }
    }
    f = next;
  }
  ASSERT_NE(a, nullptr);
  GLAY_LogicalRect r{};
  ASSERT_TRUE(glay_fragment_scrolling_area(a, &r));
  EXPECT_EQ(glay_unit_to_px(r.size.inline_size), 140);
  EXPECT_EQ(glay_unit_to_px(r.size.block_size), 80);
  ASSERT_NE(glay_fragment_transform(glay_fragment_child(a, 0)), nullptr);
}

TEST(Replaced, ObjectFitAndPositionChangeNoSize) {
  // object-fit and object-position place the image in the box and change no size: neither is refused.
  RPage p("<img id=i data-m='w40 h20 r2:1'>", kBase + " #i{display:block;object-fit:cover;object-position:left top}");
  Context cx(p.p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 40, 20));
}

// `content-visibility: auto` on a replaced element (CSS Containment 2, 4) skips its image ("the replaced content of a
// replaced element") while it is not relevant to the user, which gives it size containment: its contain-intrinsic
// size, or the last remembered size the caller kept, which the layout that had it relevant found (its content box).
TEST(Replaced, ContentVisibilityAutoSkipsItsImage) {
  struct View {
    bool relevant = false;
    bool has = false;
    GLAY_Unit w{}, h{};
  } v;
  GLAY_ViewSource src{};
  src.size = sizeof src;
  src.user = &v;
  src.relevant = [](void * user, const void *, int) {
    return static_cast<View *>(user)->relevant;
  };
  src.remembered = [](void * user, const void *, GLAY_Unit * w, GLAY_Unit * h) {
    auto * me = static_cast<View *>(user);
    *w = me->w;
    *h = me->h;
    return me->has;
  };
  RPage p("<img id=i data-m='w40 h20'>", kBase + " #i{display:block;padding:1px;content-visibility:auto;contain-intrinsic-size:auto 9px auto 7px}");
  Context cx(p.p);
  GLAY_Environment env = viewport();
  env.view = &src;
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, env));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 11, 9));
    size_t n = 1;
    glay_context_remembered_sizes(cx.c, &n);
    EXPECT_EQ(n, 0u); // size-contained while it skips: nothing recorded
  }
  v.relevant = true;
  env.version = 2;
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, env));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 42, 22));
    size_t n = 0;
    const GLAY_RememberedSize * r = glay_context_remembered_sizes(cx.c, &n);
    ASSERT_EQ(n, 1u);
    EXPECT_EQ(r[0].element, (const void *)p.el("#i"));
    EXPECT_EQ(glay_unit_to_raw(r[0].width), px(40));
    EXPECT_EQ(glay_unit_to_raw(r[0].height), px(20));
    v.w = r[0].width;
    v.h = r[0].height;
    v.has = true;
  }
  v.relevant = false;
  env.version = 3;
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx, env));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 42, 22));
}

// A replaced list item (CSS Lists 3, 4.5) increments list-item, and its ::marker has nowhere to go (its content is not
// CSS's, CSS Display 3, 2.2), so it makes no box: two of them then a counter, "ii" in lower-roman, 40px.
TEST(Replaced, AsAListItem) {
  RPage p("<div id=w><img id=i data-m='w40 h20'><img id=j data-m='w40 h20'><span id=n></span></div>",
      kBase + " #w{counter-reset:list-item} img{display:list-item;list-style-position:inside}"
              " #n::before{content:counter(list-item, lower-roman)}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#j")), R(0, 20, 40, 20));
  EXPECT_EQ(l.count(p.el("#i"), GLAY_PSEUDO_MARKER), 0u);
  EXPECT_EQ(l.at(p.el("#n"), GLAY_PSEUDO_BEFORE).w, px(40));
}

// A replaced element of a ruby display is no ruby box: one of a layout-internal display "is handled as having a used
// value of 'inline'" (CSS Display 3, 2.4), and `ruby` is an inner display type, which a replaced element does not have.
// Each is an atomic inline, beside the text and inside a ruby base alike.
TEST(Replaced, OfARubyDisplay) {
  RPage p("<div><span id=a>X</span><img id=i data-m='w40 h20' style='display:ruby-text'><img id=j data-m='w40 h20' "
          "style='display:ruby'><img id=k data-m='w40 h20' style='display:ruby-base-container'><span id=b>X</span></div>",
      kBase);
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#i")), R(20, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#j")), R(60, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#k")), R(100, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(140, 4, 20, 20)); // on the baseline, the images' bottoms
}

// A replaced element in an inter-character annotation (CSS Ruby 1, 4.1: a vertical-rl column after its base, at 60px
// here) keeps its natural size, its height down the column and its width across it, its margins its own physical sides;
// the column is as wide as the wider of it and the text.
TEST(Replaced, InAnInterCharacterAnnotation) {
  struct K {
    const char * style;
    Rect image, after;
  } cases[] = {
      {"", R(62, 10, 6, 4), R(70, 2, 20, 20)},
      {"margin:1px 2px 3px 4px", R(64, 11, 6, 4), R(72, 4, 20, 20)},
  };
  for (const K & k : cases) {
    RPage p(std::string("<div>Y<ruby>XX<rt>p<img id=i data-m='w6 h4' style='") + k.style + "'>p</rt></ruby><span id=y>Y</span></div>",
        kBase + " ruby{ruby-position:inter-character} rt{font-size:10px;line-height:1}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#i")), k.image) << k.style;
    EXPECT_EQ(l.at(p.el("#y")), k.after) << k.style;
  }
}

// Its percentages are of the annotation box: a height or a margin of its column's height, 20px by its base; a width, of
// the column's own width, which is its content's, is its natural one.
TEST(Replaced, PercentagesInAnInterCharacterAnnotation) {
  struct K {
    const char * style;
    Rect image;
    double width;
  } cases[] = {
      {"height:50%", R(62, 10, 6, 10), 10},
      {"width:50%", R(62, 13, 6, 4), 10},
      {"margin-top:10%", R(62, 14, 6, 4), 10},
  };
  for (const K & k : cases) {
    for (const char * width : {"", "width:max-content"}) {
      RPage p(std::string("<div id=m style='") + width + "'>Y<ruby>XX<rt>p<img id=i data-m='w6 h4' style='" + k.style +
              "'></rt></ruby><span id=y>Y</span></div>",
          kBase + " ruby{ruby-position:inter-character} rt{font-size:10px;line-height:1}");
      Context cx(p.p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
      EXPECT_EQ(l.at(p.el("#i")), k.image) << k.style << width;
      EXPECT_EQ(l.at(p.el("#y")).x, px(60 + k.width)) << k.style << width;
      if (*width) {
        EXPECT_EQ(l.at(p.el("#m")).w, px(80 + k.width)) << k.style;
      }
    }
  }
}

// A replaced run-in (CSS Display 3, 2.1: "Outer display types do affect replaced elements") is an atomic inline that
// joins the block after it: on its first line, before its text.
TEST(Replaced, AsARunIn) {
  RPage p("<div><img id=i data-m='w40 h20' style='display:run-in'> <div id=b><span id=s>XX</span></div></div>"
          "<div id=c><img id=k data-m='w40 h20' style='display:run-in'></div>",
      kBase);
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#b")).y, px(0));
  EXPECT_EQ(l.at(p.el("#i")).x, px(0));
  EXPECT_EQ(l.at(p.el("#s")).x, px(40));
  // With no block after it, an atomic inline in its own line.
  EXPECT_EQ(l.at(p.el("#k")).w, px(40));
}

// justify-self places a block-level replaced element in its containing block's inline axis (CSS Box Alignment 3, 6.1),
// auto margins first; its size is its own, but for a stretch that applies (an automatic width, no auto margin), which
// sizes it to fill as `width: stretch` does: "the length necessary to make its outer size as close to filling the
// alignment container as possible while still respecting the constraints imposed by min-width/max-width".
TEST(Replaced, JustifySelfPlacesABlockLevelReplacedElement) {
  struct K {
    const char * style;
    Rect at;
    const char * feature;
  } cases[] = {
      {"justify-self:center", R(80, 0, 40, 20), nullptr},
      {"justify-self:end", R(160, 0, 40, 20), nullptr},
      {"justify-self:end;margin-right:auto", R(0, 0, 40, 20), nullptr},
      {"justify-self:stretch;width:50px", R(0, 0, 50, 25), nullptr},
      // A stretch that applies fills the 200px, and the ratio gives the height; max-width holds it to 120px, start-aligned.
      {"justify-self:stretch", R(0, 0, 200, 100), nullptr},
      {"justify-self:stretch;margin-left:10px;padding:5px", R(10, 0, 190, 100), nullptr},
      {"justify-self:stretch;max-width:120px", R(0, 0, 120, 60), nullptr},
      {"justify-self:stretch;height:30px", R(0, 0, 200, 30), nullptr},
      // An auto margin: the stretch does not apply; the auto margin takes the free space.
      {"justify-self:stretch;margin-left:auto", R(160, 0, 40, 20), nullptr},
  };
  for (const K & k : cases) {
    RPage p("<div id=a><img id=i data-m='w40 h20 r2:1'></div>", kBase + " #a{width:200px} #i{display:block;" + k.style + "}");
    Context cx(p.p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), k.at) << k.style;
    if (k.feature) {
      ASSERT_EQ(cx.refused.features.size(), 1u) << k.style;
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.style;
    }
    else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.style;
    }
  }
  // The HTML Standard's "align descendants" moves a box where CSS 2 §10.3.3's over-constrained rule applies; a box whose
  // justify-self is not normal ignores that rule, and is aligned by it instead.
  RPage p("<div align=center><div id=a style='width:40px;justify-self:start'></div></div>", kBase);
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).x, 0);
}

// ---- appearance (CSS UI 4, 7.1) ----

// The initial value is none; the HTML user-agent sheet gives a form control auto, as #a has here.
TEST(Replaced, AppearanceNoneDevolvesAWidget) {
  RPage p("<div id=a data-m='w50 h20 devolve'>XY</div><div id=b data-m='w50 h20 devolve'>XY</div><div id=c data-m='w50 h20'>XY</div>",
      kBase + " #a{appearance:auto} #b,#c{appearance:none}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 50, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 1280, 20)); // its children, an ordinary block
  EXPECT_EQ(l.at(p.el("#c")), R(0, 40, 50, 20));   // not devolvable: still replaced
}

// ---- inline replaced elements ----

// An inline image sits on the baseline with its bottom margin edge (§10.8.1: a replaced element with no baseline), and
// its natural size is its contribution to its container's intrinsic size.
TEST(Replaced, AsAnAtomicInline) {
  RPage p("<div id=a>X<img id=i data-m='w40 h30 r4:3'>X</div><span id=ib><img id=j data-m='w40 h20 r2:1' style='width:50%'></span>",
      kBase + " #ib{display:inline-block}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // The strut's ascent is 16 and descent 4; the image's 30 is all above the baseline.
  EXPECT_EQ(l.at(p.el("#i")), R(20, 0, 40, 30));
  EXPECT_EQ(l.at(p.el("#a")).h, px(34));
  // A cyclic percentage: the min-content contribution resolves it against zero, the max-content behaves as auto (40).
  // The inline-block is 40 wide, and the image half that.
  EXPECT_EQ(l.at(p.el("#ib")).w, px(40));
  EXPECT_EQ(l.at(p.el("#j")).w, px(20));
  EXPECT_EQ(l.at(p.el("#j")).h, px(10));
}

// 6.4: a replaced flex item of a ratio and no natural size (an image of a viewBox alone) takes the space its container has,
// in its main axis and its cross axis, and does not shrink below it: the values both pinned browsers give
// (flex-ratio-only-image-items).
TEST(Replaced, ARatioAloneAsAFlexItemTakesTheContainersSpace) {
  RPage a("<div id=f style='display:flex;width:100px'><img id=i data-m='r2:1'></div>", kBase);
  Context ca(a.p);
  Laid la;
  ASSERT_NO_FATAL_FAILURE(lay(la, ca));
  EXPECT_EQ(la.at(a.el("#i")), R(0, 0, 100, 50));
  RPage b("<div id=f style='display:flex;width:100px'><img id=i data-m='r2:1'><img id=j data-m='r2:1'></div>", kBase);
  Context cb(b.p);
  Laid lb;
  ASSERT_NO_FATAL_FAILURE(lay(lb, cb));
  EXPECT_EQ(lb.at(b.el("#i")).w, px(100)); // an image's min-content size is the space too, so neither shrinks
  EXPECT_EQ(lb.at(b.el("#j")).x, px(100));
  RPage d("<div id=f style='display:flex;width:200px'><img id=i data-m='r2:1' style='flex:1'><img id=j data-m='r2:1' style='flex:1'></div>", kBase);
  Context cd(d.p);
  Laid ld;
  ASSERT_NO_FATAL_FAILURE(lay(ld, cd));
  EXPECT_EQ(ld.at(d.el("#i")).w, px(200)); // flex: 1 has a zero basis, and the automatic minimum is the space
  RPage e("<div id=f style='display:flex;width:150px'><img id=i data-m='r1:1' style='margin-right:50px;flex:1 0 auto'></div>", kBase);
  Context ce(e.p);
  Laid le;
  ASSERT_NO_FATAL_FAILURE(lay(le, ce));
  EXPECT_EQ(le.at(e.el("#i")), R(0, 0, 100, 100));
  RPage c("<div id=f style='display:flex;flex-direction:column;align-items:center;width:400px'><img id=i data-m='r2:1'></div>", kBase);
  Context cc(c.p);
  Laid lc;
  ASSERT_NO_FATAL_FAILURE(lay(lc, cc));
  EXPECT_EQ(lc.at(c.el("#i")), R(0, 0, 400, 200));
}

// 6.4, CSS Flexbox 1, 4.5: a replaced item's content size suggestion is its min-content size, which a specified main size does not
// give: with a definite cross size (a stretch's, or its own) it is that size through the ratio. flex-minimum-width-flex-items-013 and
// flexbox-min-width-auto-002a, b: the 999px image of a 0px container shrinks to 100px (the stretched 50px through 2:1), and one
// with a 30px minimum height to 30px.
TEST(Replaced, TheContentSizeSuggestionIgnoresTheSpecifiedMainSize) {
  RPage a("<div style='display:flex;width:0;height:50px'><img id=i data-m='w300 h150 r2:1' style='width:999px'></div>", kBase);
  Context ca(a.p);
  Laid la;
  ASSERT_NO_FATAL_FAILURE(lay(la, ca));
  EXPECT_EQ(la.at(a.el("#i")).w, px(100));
  RPage b("<div style='display:flex;width:0'><img id=i data-m='w16 h16 r1:1' style='width:100px;min-height:30px'></div>", kBase);
  Context cb(b.p);
  Laid lb;
  ASSERT_NO_FATAL_FAILURE(lay(lb, cb));
  EXPECT_EQ(lb.at(b.el("#i")).w, px(30));
  RPage c("<div style='display:flex;width:0'><img id=i data-m='w16 h16 r1:1' style='width:100px;height:30px'></div>", kBase);
  Context cc(c.p);
  Laid lc;
  ASSERT_NO_FATAL_FAILURE(lay(lc, cc));
  EXPECT_EQ(lc.at(c.el("#i")).w, px(30));
}

// 6.4, CSS Align 3, 8 and CSS Flexbox 1, 9.8: a percentage gap of a wrapping column container whose block size its own flex
// container imposes without making it definite has no basis, so it is zero and does not make the second item wrap (the
// web-platform-tests' gap-percentage-wrap); where the imposed size is definite (the container's main size is) it resolves.
TEST(Flex, APercentageGapOfAnImposedBlockSizeIsZero) {
  const std::string sheet = ".w{display:flex;flex-direction:column;align-items:flex-start} .o{display:flex;flex-flow:column wrap;align-items:flex-start;gap:1%}"
                            ".i{width:100px;height:50px}";
  RPage a("<div class=w><div class=o id=o><div class=i id=a></div><div class=i id=b></div></div></div>", kBase + sheet);
  Context ca(a.p);
  Laid la;
  ASSERT_NO_FATAL_FAILURE(lay(la, ca));
  EXPECT_EQ(la.at(a.el("#o")), R(0, 0, 100, 100));
  EXPECT_EQ(la.at(a.el("#b")), R(0, 50, 100, 50));
  RPage b("<div class=w style='height:300px'><div class=o id=o><div class=i id=a></div><div class=i id=b></div></div></div>", kBase + sheet);
  Context cb(b.p);
  Laid lb;
  ASSERT_NO_FATAL_FAILURE(lay(lb, cb));
  // A definite 100px, a 1px gap: the second item wraps, and the container is as wide as its two columns (9.4, step 7), with a gap of 1% of
  // that between them (Chromium; the ruling in the corpus, flex-column-fit-wrapped).
  EXPECT_EQ(lb.at(b.el("#o")), R(0, 0, 200, 100));
  EXPECT_EQ(lb.at(b.el("#b")).x, px(102));
}

// 6.4, CSS Align 3, 9.1: a baseline value in a column container, whose items' baselines are not in its cross axis, still puts the
// items of a line in a group: members at the group's left edge, and the group flush with the line's cross-start edge, which wrap-reverse
// makes the right one (the web-platform-tests' align-baseline; flex-baseline-column-fallback).
TEST(Flex, BaselineItemsOfAColumnShareAGroup) {
  const std::string sheet = ".c{display:flex;flex-direction:column;width:200px;align-items:baseline}";
  RPage a("<div class=c id=c><div id=a style='width:20px'></div><div id=b style='width:70px'></div></div>", kBase + sheet);
  Context ca(a.p);
  Laid la;
  ASSERT_NO_FATAL_FAILURE(lay(la, ca));
  EXPECT_EQ(la.at(a.el("#a")).x, px(0));
  RPage b("<div class=c id=c style='flex-wrap:wrap-reverse'><div id=a style='width:20px;height:10px'></div><div id=b style='width:70px;height:10px'></div></div>", kBase + sheet);
  Context cb(b.p);
  Laid lb;
  ASSERT_NO_FATAL_FAILURE(lay(lb, cb));
  EXPECT_EQ(lb.at(b.el("#a")).x, px(130));
  EXPECT_EQ(lb.at(b.el("#b")).x, px(130));
}

// A widget the caller draws has its own baseline.
TEST(Replaced, AWidgetsBaseline) {
  RPage p("<div id=a>X<span id=w data-m='w40 h30 base10'></span>X</div>", kBase);
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // Its baseline 10px down is on the line's, 16px down from the line's top: it sticks up 0, the strut's ascent wins;
  // it sticks down 20 below the baseline.
  EXPECT_EQ(l.at(p.el("#w")), R(20, 6, 40, 30));
  EXPECT_EQ(l.at(p.el("#a")).h, px(36));
}

// ---- generated content: <image> (CSS Generated Content 3, 2) ----

TEST(Generated, AnImageOnAnElementReplacesIt) {
  RPage p("<div id=a>XX</div><div id=b>XX</div><div id=c><div id=k></div></div><div id=d></div>",
      kBase + " #a{content:url(w40_h20_r2:1)} #b{content:url(bad)} #c,#d::before{content:url(w40_h20_r2:1);display:contents} #k{height:7px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 40, 20));
  // An invalid image: replaced with nothing, 0x0.
  EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 0, 0));
  // display: contents leaves nothing to replace: the contents are laid out, and those of a pseudo-element are its image.
  EXPECT_EQ(l.count(p.el("#c")), 0u);
  EXPECT_EQ(l.at(p.el("#k")), R(0, 20, 1280, 7));
  EXPECT_EQ(l.at(p.el("#d")).h, px(24)); // the image 20 high on the baseline, and the descent
}

// An image in a ::before is content before any letter: there is no ::first-letter (CSS Pseudo 4, 3.2), and the text after
// it is set at its own size.
TEST(Generated, AnImageBeforeTheFirstLetter) {
  RPage p("<div id=a><span id=s>X</span></div>", kBase + " #a::before{content:url(w40_h20_r2:1) 'Y'} #a::first-letter{font-size:40px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).x, px(60));
  EXPECT_EQ(l.at(p.el("#s")).w, px(20));
}

TEST(Generated, ImagesInAPseudoElement) {
  RPage p("<div id=a></div><div id=b></div><div id=c></div><div id=d></div>",
      kBase + " #a::before{content:url(w40_h20_r2:1)} #b::before{content:'A' url(w10_h10) 'B'}"
              " #c::before{content:url(bad) 'A'} #d::before{content:url(w40_h20_r2:1);width:80px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // A lone image makes the pseudo-element itself replaced: 40x20, on the baseline.
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_BEFORE), R(0, 0, 40, 20));
  // ...whose own sizing properties apply.
  EXPECT_EQ(l.at(p.el("#d"), GLAY_PSEUDO_BEFORE).w, px(80));
  EXPECT_EQ(l.at(p.el("#d"), GLAY_PSEUDO_BEFORE).h, px(40));
  // Among text: an anonymous inline replaced box between the two runs, 20 + 10 + 20 wide.
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_BEFORE).w, px(50));
  // An invalid image among other content is skipped.
  EXPECT_EQ(l.at(p.el("#c"), GLAY_PSEUDO_BEFORE).w, px(20));
  EXPECT_GE(p.caller.images, 4);
}

// The content ordinals of the boxes of `node`'s ::before that have fragments, in fragment order, the text runs' and the
// pseudo-element's own box's zeros left out.
void before_images(const GLAY_Fragment * f, const void * node, std::vector<size_t> & out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_BEFORE && glay_box_content_image(b)) {
      out.push_back(glay_box_content_image(b));
    }
    before_images(k, node, out);
  }
}

// Each image of a content list says which it is, an invalid one counted though it makes no box; a counter style's
// symbol is not one of them.
TEST(Generated, AnImageBoxSaysWhichImageOfTheContentItIs) {
  RPage p("<div id=a></div><div id=b></div>",
      kBase + " div{counter-reset:c 2} #a::before{content:url(w10_h10) 'x' url(bad) url(w20_h10)}"
              " #b::before{content:counter(c, symbols(cyclic url(w10_h10))) url(w10_h10)}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  std::vector<size_t> a, b;
  before_images(glay_layout_result_fragment(l.result), p.el("#a"), a);
  before_images(glay_layout_result_fragment(l.result), p.el("#b"), b);
  EXPECT_EQ(a, (std::vector<size_t>{1, 3}));
  EXPECT_EQ(b, (std::vector<size_t>{1}));
  EXPECT_EQ(glay_box_content_image(nullptr), 0u);
}

// The widths in px of the fragments of `node`'s ::before and of the boxes in it that have fragments (its text runs have
// none), in fragment order.
void before_widths(const GLAY_Fragment * f, const void * node, std::vector<int64_t> & out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_BEFORE) {
      out.push_back(glay_unit_to_raw(glay_fragment_size(k).inline_size) / 64);
    }
    before_widths(k, node, out);
  }
}

const GLAY_Fragment * before_fragment(const GLAY_Fragment * f, const void * node, GLAY_Pseudo pseudo) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && glay_box_node(b) == node && glay_box_pseudo(b) == pseudo) {
    return f;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = before_fragment(glay_fragment_child(f, i), node, pseudo);
    if (k) {
      return k;
    }
  }
  return nullptr;
}

// The items of a horizontal flex or grid container `node` (its ::before), in box order: `t` an anonymous block, `i` an image,
// `b` another, each as "kind x,y widthxheight" in px, in the container's border box.
std::string items(const Laid & l, const void * node, GLAY_Pseudo pseudo = GLAY_PSEUDO_BEFORE) {
  const GLAY_Fragment * f = before_fragment(glay_layout_result_fragment(l.result), node, pseudo);
  std::string out;
  for (const GLAY_Box * b = f ? glay_box_first_child(glay_fragment_box(f)) : nullptr; b; b = glay_box_next_sibling(b)) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      if (glay_fragment_box(k) != b) {
        continue;
      }
      GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      GLAY_LogicalSize size = glay_fragment_size_in(k, glay_fragment_flow(f));
      char s[96];
      std::snprintf(s, sizeof s, "%s%s %g,%g %gx%g", out.empty() ? "" : "; ",
          glay_box_anonymous(b) ? "t" : glay_box_content_image(b) ? "i" : "b", glay_unit_to_raw(at.inline_offset) / 64.0,
          glay_unit_to_raw(at.block_offset) / 64.0, glay_unit_to_raw(size.inline_size) / 64.0, glay_unit_to_raw(size.block_size) / 64.0);
      out += s;
    }
  }
  return out;
}

// The content of a pseudo-element that is a flex or grid container (CSS Flexbox 1, 4; CSS Grid 2, 6): each run of text is
// one anonymous item, and each image, an "inline anonymous replaced element" (CSS Generated Content 3, 2), one of its own.
TEST(Generated, AFlexOrGridPseudoElementsContentMakesItems) {
  const struct {
    const char * style;
    const char * want;
  } cases[] = {
      {"display:flex;content:'A' counter(c) 'B'", "t 0,0 60x20"},
      {"display:grid;width:90px;content:'A' counter(c) 'B'", "t 0,0 90x20"},
      {"display:flex;gap:5px;content:'A' url(w30_h30_r1:1) 'B'", "t 0,0 20x30; i 25,0 30x30; t 60,0 20x30"},
      {"display:inline-flex;gap:5px;content:url(w30_h30_r1:1) url(w10_h10_r1:1)", "i 0,0 30x30; i 35,0 10x30"},
      {"display:grid;gap:5px;justify-content:start;content:'A' url(w30_h30_r1:1)", "t 0,0 30x20; i 0,25 30x30"},
      // An empty string makes no text, and so no item; an invalid image makes no box, and the text around it is one run; white space is text.
      {"display:flex;gap:5px;content:url(w30_h30_r1:1) '' url(w10_h10_r1:1);align-items:start", "i 0,0 30x30; i 35,0 10x10"},
      {"display:flex;gap:5px;content:'A' url(bad) 'B'", "t 0,0 40x20"},
      {"display:flex;gap:5px;white-space:pre;content:url(w30_h30_r1:1) ' ' url(w30_h30_r1:1)",
          "i 0,0 30x30; t 35,0 20x30; i 60,0 30x30"},
      {"display:flex;content:''", ""},
      // A counter's image symbol and a leader are of the text.
      {"display:flex;content:'A' counter(c, symbols(cyclic url(w10_h10))) 'B'", "t 0,0 50x20"},
      // The container's own box properties, `order` and the item properties are not the items'.
      {"display:flex;content:'A' url(w30_h30_r1:1);padding:3px;margin:4px;min-width:200px;order:2;flex-grow:1;align-self:end;"
       "position:relative;left:9px;align-items:start",
          "t 3,3 20x20; i 23,3 30x30"},
      {"display:grid;justify-content:start;content:'A' url(w30_h30_r1:1);grid-template:20px 30px / 40px 40px;grid-area:2 / 2;"
       "justify-self:end;margin:4px",
          "t 0,0 40x20; i 40,0 30x30"},
      // A legacy box's inline-level content is one item, the images of it too.
      {"display:-webkit-box;content:'A' url(w10_h10_r1:1) 'B'", "t 0,0 50x20"},
  };
  for (const auto & k : cases) {
    RPage p("<div id=a></div>", kBase + " #a{counter-reset:c 5} #a::before{" + k.style + "}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << k.style;
    EXPECT_EQ(items(l, p.el("#a")), k.want) << k.style;
  }
}

// Where the fragment of `box` is in the root's, in the logical directions of each fragment on the way, in px; false for none.
bool place_of(const GLAY_Fragment * f, const GLAY_Box * box, double & along, double & across) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
    double in = 0, down = 0;
    if (glay_fragment_box(k) == box || place_of(k, box, in, down)) {
      along = in + glay_unit_to_raw(at.inline_offset) / 64.0;
      across = down + glay_unit_to_raw(at.block_offset) / 64.0;
      return true;
    }
  }
  return false;
}

// An image among the text of a pseudo-element has none of its box properties: neither moved nor faded twice.
TEST(Generated, AnImageInTextHasAnAnonymousBoxsStyle) {
  for (const char * mode : {"horizontal-tb", "vertical-rl"}) {
    const auto at = [&](const char * style) {
      RPage p("<div id=a></div>", kBase + " #a{writing-mode:" + mode + "} #a::before{" + style + "content:'A' url(w30_h30_r1:1)}");
      Context cx(p.p);
      Laid l;
      lay(l, cx);
      const GLAY_Fragment * f = before_fragment(glay_layout_result_fragment(l.result), p.el("#a"), GLAY_PSEUDO_BEFORE);
      EXPECT_NE(f, nullptr) << style;
      const GLAY_Box * image = f ? glay_box_next_sibling(glay_box_first_child(glay_fragment_box(f))) : nullptr;
      EXPECT_EQ(glay_box_content_image(image), 1u) << style;
      EXPECT_NE(glay_box_style(image), glay_box_content_style(image)) << style;
      EXPECT_EQ(glay_box_content_style(image), glay_box_style(glay_box_parent(image))) << style;
      double box[2], in[2];
      EXPECT_TRUE(place_of(glay_layout_result_fragment(l.result), glay_box_parent(image), box[0], box[1])) << style;
      EXPECT_TRUE(place_of(glay_layout_result_fragment(l.result), image, in[0], in[1])) << style;
      return std::vector<double>{in[0] - box[0], in[1] - box[1]};
    };
    EXPECT_EQ(at("position:relative;top:10px;left:5px;"), at("")) << mode;
  }
}

// The image's box has a style of its own, its initial values and what it inherits, and names the style its image is in.
TEST(Generated, AnImageItemHasAnAnonymousBoxsStyle) {
  RPage p("<div id=a></div>", kBase + " #a::before{display:flex;color:red;opacity:.5;content:'A' url(w30_h30_r1:1)}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const GLAY_Box * f = glay_fragment_box(before_fragment(glay_layout_result_fragment(l.result), p.el("#a"), GLAY_PSEUDO_BEFORE));
  const GLAY_Box * image = glay_box_next_sibling(glay_box_first_child(f));
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(glay_box_content_image(image), 1u);
  EXPECT_EQ(glay_box_content_style(image), glay_box_style(f));
  EXPECT_NE(glay_box_style(image), glay_box_style(f));
  EXPECT_EQ(glay_box_content_style(f), glay_box_style(f));
  EXPECT_EQ(glay_box_content_style(nullptr), nullptr);
  auto value = [](const GLAY_Box * b, const char * name) {
    return gmark_css_computed_root(static_cast<const GMARK_CSS_Computed_Style *>(glay_box_style(b)),
        gmark_css_registry_find_property(registry(), name, std::strlen(name)));
  };
  EXPECT_EQ(value(image, "opacity")->number, 1.0);
  EXPECT_EQ(value(f, "opacity")->number, 0.5);
}

// The text of a `display: contents` pseudo-element joins the text beside it, and so does an image of it, in the same
// anonymous item (as both pinned browsers); an empty one makes none.
TEST(Generated, AContentsPseudoElementsImageAmongItems) {
  const struct {
    const char * body;
    const char * content;
    const char * want;
  } cases[] = {
      {"x<div></div>", "'A'", "t 0,0 40x20; b 45,0 0x20"},
      {"x<div></div>", "'A' url(w30_h30_r1:1) 'B'", "t 0,0 90x34; b 95,0 0x34"},
      {"<div></div>", "''", "b 0,0 0x0"},
      {"<div></div>", "url(w30_h30_r1:1) url(w10_h10_r1:1)", "t 0,0 40x34; b 45,0 0x34"},
  };
  for (const auto & k : cases) {
    RPage p(std::string("<div id=a>") + k.body + "</div>",
        kBase + " #a{display:flex;gap:5px} #a::before{display:contents;content:" + k.content + "}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << k.content;
    EXPECT_EQ(items(l, p.el("#a"), GLAY_PSEUDO_NONE), k.want) << k.content;
  }
}

// ::first-line's twin of an inline-flex ::before holds the same items, in its style.
TEST(Generated, AFlexPseudoElementOnAFirstLine) {
  RPage p("<div id=a>x</div>",
      kBase + " #a::before{display:inline-flex;content:'A' url(w1_h1_r1:1)} #a::first-line{font-size:40px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(items(l, p.el("#a")), "t 0,0 40x40; i 40,0 1x40");
}

// A change of the content or the display makes the boxes again, as a first layout would.
TEST(Generated, AFlexPseudoElementRestyled) {
  const char * const classes[] = {"", "b", "c", "d", "e", "f", ""};
  const std::string sheet = kBase + " #a::before{display:flex;gap:5px;content:'A'} #a.b::before{content:'A' url(w30_h30_r1:1)}"
                                    " #a.c::before{display:block} #a.d::before{display:grid;content:url(w30_h30_r1:1) 'BB'}"
                                    " #a.e::before{content:none} #a.f::before{display:contents;content:'A' url(w30_h30_r1:1)}";
  RPage p("<div id=a>x</div>", sheet);
  Context cx(p.p);
  for (const char * cls : classes) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "class", cls, std::strlen(cls)), GMARK_TREE_OK);
    p.p.sync();
    GLAY_Change change = {p.el("#a"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    Laid l, want;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << cls;
    RPage q(std::string("<div id=a class='") + cls + "'>x</div>", sheet);
    Context fresh(q.p);
    ASSERT_NO_FATAL_FAILURE(lay(want, fresh)) << cls;
    EXPECT_EQ(items(l, p.el("#a")), items(want, q.el("#a"))) << cls;
    EXPECT_EQ(l.at(p.el("#a")), want.at(q.el("#a"))) << cls;
  }
}

// A counter style's image symbols (CSS Counter Styles 3, symbols): "Images are rendered as inline replaced elements",
// whose default object size is 1em square, among the text runs of the representation. Here 20px Ahem: '[' and ']' are
// 20 each.
TEST(Generated, CounterStyleImageSymbols) {
  RPage p("<div id=a></div><div id=b></div><div id=c></div><div id=d></div><div id=e>X</div><div id=f></div>",
      kBase + " div{counter-reset:c 2}"
              " #a::before{content:'[' counter(c, symbols(cyclic url(w10_h10))) ']'}"
              " #b::before{content:counter(c, symbols(numeric url(w10_h10) url(w30_h30)))}" // 2 is "10": 30 then 10
              " #c::before{content:counter(c, symbols(cyclic url(r1:1)))}"                  // no natural size: 1em
              " #d::before{content:'A' counter(c, symbols(cyclic url(bad))) 'B'}"           // invalid: no image
              " #e{display:list-item;list-style-position:inside;list-style-type:symbols(cyclic url(w10_h10))}"
              " #f::before{content:'A' counters(c, '-', symbols(numeric url(w10_h10) url(w30_h30))) url(w10_h10)}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_BEFORE).w, px(50));
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_BEFORE).w, px(40));
  EXPECT_EQ(l.at(p.el("#c"), GLAY_PSEUDO_BEFORE).w, px(20));
  EXPECT_EQ(l.at(p.el("#d"), GLAY_PSEUDO_BEFORE).w, px(40));
  // The marker: the symbol, then the suffix of a symbols() style, a space.
  EXPECT_EQ(l.at(p.el("#e"), GLAY_PSEUDO_MARKER).w, px(30));
  // Text, the representation's two images, then an image of the content: 20 + 30 + 10 + 10, in that order.
  EXPECT_EQ(l.at(p.el("#f"), GLAY_PSEUDO_BEFORE).w, px(70));
  std::vector<int64_t> widths;
  before_widths(glay_layout_result_fragment(l.result), p.el("#f"), widths);
  EXPECT_EQ(widths, (std::vector<int64_t>{70, 30, 10, 10}));
}

// ---- marker images (CSS Lists 3, 3.3) ----

TEST(Marker, ListStyleImage) {
  RPage p("<div id=a>X</div><div id=b>X</div><div id=c>X</div><div id=d>X</div>",
      kBase + " div{display:list-item;list-style-position:inside}"
              " #a{list-style-image:url(w10_h10)} #b{list-style-image:url(bad)} #c{list-style-image:url(r1:1)}"
              " #d{list-style-image:url()}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // The image, then a space: 10 + 20, and the text after it.
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER).w, px(30));
  // An invalid image: the list-style-type's marker, a disc: its shape's 5px, 1px and 1em inside (Ahem at 20px).
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_MARKER).w, px(26));
  // No natural size: the default object size of a marker image is 1em square.
  EXPECT_EQ(l.at(p.el("#c"), GLAY_PSEUDO_MARKER).w, px(40));
}

// An outside marker image is in its list item's first line box: a tall one makes that line taller (its 30px above the
// baseline, the strut's 4 below).
TEST(Marker, AnOutsideImageGrowsTheFirstLine) {
  RPage p("<div id=a>X</div><div id=b>X</div>",
      kBase + " div{display:list-item;margin-left:50px} #a{list-style-image:url(w10_h10)} #b{list-style-image:url(w30_h30)}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(20));
  EXPECT_EQ(l.at(p.el("#b")).h, px(34));
}

// ---- the HTML Standard's rendering rules ----

TEST(Html, AlignAndCenterAlignDescendants) {
  RPage p("<div align=center><div id=a></div></div><center><div id=b></div></center><div align=right><div id=c></div></div>"
          "<div align=center><div id=d style='margin-left:10px'></div></div><div align=center><div id=e style='margin:0 auto 0 0'></div></div>",
      kBase + " #a,#b,#c,#d,#e{width:100px;height:1px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).x, px(590));
  EXPECT_EQ(l.at(p.el("#b")).x, px(590));
  EXPECT_EQ(l.at(p.el("#c")).x, px(1180));
  // Margins as given are kept: the leftover is shared outside them.
  EXPECT_EQ(l.at(p.el("#d")).x, px(595));
  // An auto margin: the usual rules.
  EXPECT_EQ(l.at(p.el("#e")).x, px(0));
}

// The user-agent sheet makes a marquee an inline-block that clips.
TEST(Html, AMarqueeUpOrDownIs200pxTall) {
  RPage p("<marquee id=a direction=up>X</marquee><marquee id=b>X</marquee><marquee id=c direction=down style='height:10px'>X</marquee>"
          "<marquee id=d direction=up style='zoom:2'>X</marquee>",
      kBase);
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(200));
  EXPECT_EQ(l.at(p.el("#b")).h, px(20));
  EXPECT_EQ(l.at(p.el("#c")).h, px(10));
  EXPECT_EQ(l.at(p.el("#d")).h, px(400)); // a natural size, so multiplied by the effective zoom
}

TEST(Html, AnImageThatRepresentsText) {
  RPage p("<div id=a><img id=i alt='AB' data-m='w40 h20'></div><div id=b><img id=j alt='CD' data-m='w40 h20'></div>", kBase, "AB");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // The caller says #i represents its text: an inline box with "AB" in it, 40x20; #j is its image.
  EXPECT_EQ(l.at(p.el("#a")).h, px(20));
  EXPECT_EQ(l.at(p.el("#j")), R(0, 20, 40, 20));
}

TEST(Html, AnImageAlignedMiddle) {
  RPage p("<div id=a>X<img id=i align=middle data-m='w40 h20'></div>", kBase);
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // Its vertical middle on the baseline: 10 above and 10 below, the strut's 16 above and 4 below.
  EXPECT_EQ(l.at(p.el("#i")), R(20, 6, 40, 20));
  EXPECT_EQ(l.at(p.el("#a")).h, px(26));
}

// ---- incremental layout ----

TEST(Replaced, AStyleChangeResizesIt) {
  RPage p("<img id=i data-m='w40 h20 r2:1 swap'>", kBase + " #i{display:block}");
  Context cx(p.p);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 20, 40));
  }
  GMARK_Tree_Node * i = p.el("#i");
  ASSERT_EQ(gmark_tree_element_set_attribute(i, nullptr, nullptr, "style", "image-orientation:none", std::strlen("image-orientation:none")),
      GMARK_TREE_OK);
  p.p.sync();
  GLAY_Change ch{i, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 40, 20));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// Form controls and `marquee` are compressible replaced elements (CSS Sizing 3, 5.2.2): a cyclic percentage in their
// preferred inline size is zero for their min-content contribution, so a `min-content` box around one is as wide as
// what is added to the percentage. Button-like inputs are none, and neither pinned browser compresses a max size.
TEST(Replaced, ACompressibleFormControl) {
  const struct {
    const char * control, * style;
    double parent, control_width;
  } cases[] = {{"input", "width:50%", 0, 0}, {"input type=range", "width:50%", 0, 0}, {"input type=color", "width:50%", 0, 0},
      {"input type=checkbox", "width:50%", 0, 0}, {"select", "width:50%", 0, 0}, {"textarea", "width:50%", 0, 0},
      {"progress", "width:50%", 0, 0}, {"meter", "width:50%", 0, 0}, {"input", "width:calc(50% + 10px)", 10, 15},
      {"input", "max-width:50%", 100, 50}, {"input type=button", "width:50%", 100, 50}, {"input type=SUBMIT", "width:50%", 100, 50},
      {"input type=date", "width:50%", 100, 50},
      /* A slider with a percentage width has no min-content size either; a text field keeps its own. */
      {"input type=range", "width:50%;min-width:min-content", 0, 0}, {"input", "width:50%;min-width:min-content", 100, 100}, {"button", "width:50%", 100, 50}, {"div", "width:50%", 100, 50}};
  const char * displays[] = {"#a{width:min-content}", "#a{display:grid;width:min-content;grid-template-columns:min-content}",
      "#a{display:flex;flex-direction:column;align-items:flex-start;width:min-content}"};
  for (const char * around : displays) {
    for (const auto & k : cases) {
      std::string name(k.control, std::strcspn(k.control, " "));
      std::string html = std::string("<div id=a><") + k.control + " id=c>" + (name == "input" ? "" : "</" + name + ">") + "</div>";
      RPage p(html.c_str(), kBase + " #c{display:block;contain:size;contain-intrinsic-size:100px 10px;" + k.style + "} " + around);
      Context cx(p.p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_EQ(l.at(p.el("#a")).w, px(k.parent)) << k.control << " {" << k.style << "} " << around;
      EXPECT_EQ(l.at(p.el("#c")).w, px(k.control_width)) << k.control << " {" << k.style << "} " << around;
    }
  }
}

// A slider whose height is a percentage has no min-content height, as both pinned browsers have it: in a row the
// control's own 20px makes, it is half the row, where a text field keeps its own height.
TEST(Replaced, ASliderOfAPercentageHeightInAGridRow) {
  const struct {
    const char * control;
    double h;
  } cases[] = {{"input type=range", 10}, {"input", 20}};
  for (const auto & k : cases) {
    std::string html = std::string("<div id=g><") + k.control + " id=c></div>";
    RPage p(html.c_str(), kBase + " #g{display:grid;grid-template-rows:min-content} #c{display:block;contain:size;"
                                  "contain-intrinsic-size:100px 20px;height:50%;min-height:min-content}");
    Context cx(p.p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#g")).h, px(20)) << k.control;
    EXPECT_EQ(l.at(p.el("#c")).h, px(k.h)) << k.control;
    /* In a block of a definite height too. */
    RPage q(html.c_str(), kBase + " #g{height:20px} #c{display:block;contain:size;contain-intrinsic-size:100px 20px;height:50%;"
                                  "min-height:min-content}");
    Context qx(q.p);
    Laid m;
    ASSERT_NO_FATAL_FAILURE(lay(m, qx));
    EXPECT_EQ(m.at(q.el("#c")).h, px(k.h)) << k.control;
  }
}

// An atomic initial letter (CSS Inline 3, Initial Letter Layout): an image's automatic block size "is determined as for
// an inline initial letter with border-box alignment, and is definite", the body's cap height (16px) and one line
// (20px), 36px; its natural ratio makes it 72px wide, in its layout and in its contribution to a max-content container
// (72px and 40px, the space collapsed away: the letter counted once). A definite height is its own.
TEST(Replaced, AnAtomicInitialLetter) {
  RPage p("<div id=a><img id=i data-m='w40 h20 r2:1'> XX</div><div id=b><img id=j data-m='w40 h20 r2:1'> XX</div>"
          "<div id=c><img id=k data-m='w40 h20 r2:1'> XX</div>",
      kBase + " div{width:200px} img{initial-letter:2} #b{width:max-content} #k{height:10px}");
  Context cx(p.p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 72, 36));
  EXPECT_EQ(l.at(p.el("#b")).w, px(112));
  EXPECT_EQ(l.at(p.el("#k")).w, px(20));
  EXPECT_EQ(l.at(p.el("#k")).h, px(10));
}

// ---- a frame sized by its content: what the framed document's layout measures, and the locked initial containing block ----

namespace {

GLAY_Environment frame_viewport(int width, int height) {
  bool c = false;
  GLAY_Environment env = viewport();
  env.viewport_width = glay_unit_from_raw(static_cast<int64_t>(width) * 64, &c);
  env.viewport_height = glay_unit_from_raw(static_cast<int64_t>(height) * 64, &c);
  return env;
}

} // namespace

// CSS Sizing 4, the internal layout intrinsic size, in a 300x150 frame: each case as Chromium 159 sized an `iframe` of it.
TEST(Replaced, TheContentSizeOfAFramedDocument) {
  const struct {
    const char * body, * sheet;
    int width, height; // -1: not asked
  } cases[] = {
      {"<div style='height:50px;width:60px'></div>", "", 300, 50},
      {"", "", -1, 0},
      {"<div style='height:400px'></div>", "html{display:none}", -1, 0},
      {"<div style='height:50px'></div>", "html{margin:20px 0 30px}", -1, 100},
      {"<div style='height:50px;margin-bottom:30px'></div>", "html{padding-bottom:30px;border-bottom:5px solid}", -1, 115},
      {"<div style='height:50px'></div><div style='position:absolute;top:300px;height:40px;width:10px'></div>", "", -1, 340},
      {"<div style='height:50px'></div><div style='position:fixed;top:500px;height:10px;width:10px'></div>", "", -1, 50},
      {"<div style='height:50px'></div><div style='position:absolute;top:-300px;height:40px;width:10px'></div>", "", -1, 50},
      {"<div style='height:50px'></div>", "html,body{height:100%}", -1, 150},
      {"<div style='height:50px'></div>", "html{height:20px}", -1, 50},
      {"<div style='height:10px'></div>", "html{width:200px;margin-left:50px}", 250, 10},
      {"<div style='height:10px;width:500px'></div>", "", 500, 10},
      {"<div style='height:10px;width:250px'></div>", "html{width:100px}", 250, -1},
      {"<div style='height:10px;width:40px'></div>", "html{writing-mode:vertical-rl}", 40, -1},
      {"<div style='height:10px'></div>", "html{direction:rtl;width:200px}", 200, 10},
  };
  for (const auto & k : cases) {
    RPage p(k.body, std::string("body{margin:0} ") + k.sheet);
    Context cx(p.p);
    const GLAY_Environment env = frame_viewport(300, 150);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, env));
    GLAY_Unit w{}, h{};
    ASSERT_TRUE(glay_result_content_size(l.result, &env, &w, &h)) << k.body << " " << k.sheet;
    if (k.width >= 0) {
      EXPECT_EQ(glay_unit_to_raw(w), px(k.width)) << k.body << " " << k.sheet;
    }
    if (k.height >= 0) {
      EXPECT_EQ(glay_unit_to_raw(h), px(k.height)) << k.body << " " << k.sheet;
    }
  }
}

// The frame has been sized to its content, and the block is locked at what it was: percentages are of that, fixed boxes of
// the frame. (Viewport units are the cascade's, which the caller gives the frame's size.)
TEST(Replaced, ALockedInitialContainingBlock) {
  RPage p("<div id=flow style='height:50%'></div><div id=abs style='position:absolute;top:0;height:50%;width:10px'></div>"
         "<div id=fixed style='position:fixed;bottom:0;height:10px;width:10px'></div>",
      "html,body{margin:0;height:100%}");
  Context cx(p.p);
  GLAY_Environment env = frame_viewport(300, 400);
  Laid unlocked;
  ASSERT_NO_FATAL_FAILURE(lay(unlocked, cx, env));
  EXPECT_EQ(unlocked.at(p.el("#abs")).h, px(200));
  GLAY_Environment locked = env;
  locked.lock_icb_height = true;
  locked.icb_height = frame_viewport(300, 150).viewport_height;
  EXPECT_FALSE(glay_environment_equal(&env, &locked));
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx, locked));
  EXPECT_EQ(l.at(p.el("#flow")).h, px(75));
  EXPECT_EQ(l.at(p.el("#abs")).h, px(75));
  EXPECT_EQ(l.at(p.el("#fixed")).y, px(390));
  EXPECT_EQ(glay_unit_to_raw(glay_fragment_size(glay_layout_result_fragment(l.result)).block_size), px(400));
  // The width is not locked: a wider frame is a wider block.
  locked.viewport_width = frame_viewport(500, 400).viewport_width;
  Laid wider;
  ASSERT_NO_FATAL_FAILURE(lay(wider, cx, locked));
  EXPECT_EQ(wider.at(p.el("#flow")).w, px(500));
}

TEST(Replaced, TheAxisFrameSizingNames) {
  const struct {
    const char * style;
    GLAY_FrameSizing want;
  } cases[] = {{"", GLAY_FRAME_SIZING_NONE}, {"frame-sizing:content-width", GLAY_FRAME_SIZING_WIDTH},
      {"frame-sizing:content-height", GLAY_FRAME_SIZING_HEIGHT}, {"frame-sizing:content-inline-size", GLAY_FRAME_SIZING_WIDTH},
      {"frame-sizing:content-block-size", GLAY_FRAME_SIZING_HEIGHT}, {"frame-sizing:content-inline-size;writing-mode:vertical-rl", GLAY_FRAME_SIZING_HEIGHT},
      {"frame-sizing:content-block-size;writing-mode:vertical-rl", GLAY_FRAME_SIZING_WIDTH}};
  for (const auto & k : cases) {
    RPage p(std::string("<div id=d style='") + k.style + "'></div>", "");
    GMARK_CSS_Computed_Style * style = nullptr;
    const GLAY_StyledTree * tree = p.p.tree;
    GLAY_Error error{};
    uint64_t version = 0;
    ASSERT_EQ(tree->style(tree->user, p.el("#d"), GLAY_PSEUDO_NONE, &style, &version, &error), GLAY_OK);
    EXPECT_EQ(glay_frame_sizing(registry(), style), k.want) << k.style;
    gmark_css_computed_free(style);
  }
}

// The lock in the other axis, in a vertical flow, and both with a device pixel ratio, where the environment's sizes are in CSS
// pixels and the layout's in the device's.
TEST(Replaced, ALockedWidthInEachFlowAndAtADevicePixelRatio) {
  const char * flows[] = {"", "html{writing-mode:vertical-rl}"};
  for (const char * flow : flows) {
    for (const double ratio : {1.0, 2.0}) {
      const AtRatio at(ratio);
      RPage p("<div id=flow style='width:50%;height:50%'></div>"
             "<div id=fixed style='position:fixed;right:0;top:0;height:10px;width:10px'></div>",
          std::string("html,body{margin:0;width:100%;height:100%} ") + flow);
      Context cx(p.p);
      GLAY_Environment env = frame_viewport(400, 300);
      env.device_pixel_ratio = ratio;
      GLAY_Environment locked = env;
      locked.lock_icb_width = true;
      locked.icb_width = frame_viewport(200, 300).viewport_width;
      EXPECT_FALSE(glay_environment_equal(&env, &locked));
      GLAY_Environment wider = locked;
      wider.icb_width = env.viewport_width;
      EXPECT_FALSE(glay_environment_equal(&locked, &wider));
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx, locked));
      EXPECT_EQ(l.at(p.el("#flow")).w, px(static_cast<int>(100 * ratio))) << flow << ratio;
      EXPECT_EQ(l.at(p.el("#flow")).h, px(static_cast<int>(150 * ratio))) << flow << ratio;
      EXPECT_EQ(l.at(p.el("#fixed")).x, px(static_cast<int>(390 * ratio))) << flow << ratio;
    }
  }
}

// What is measured is in CSS px whatever the device pixel ratio, is the margins of the boxes of a root that holds them, and
// is refused for what is no document's layout.
TEST(Replaced, TheContentSizeAtADevicePixelRatioAndItsRefusals) {
  const AtRatio at(2.0);
  RPage p("<div style='height:50px;width:60px'></div>", "body{margin:0}");
  Context cx(p.p);
  GLAY_Environment env = frame_viewport(300, 150);
  env.device_pixel_ratio = 2.0;
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx, env));
  GLAY_Unit w{}, h{};
  ASSERT_TRUE(glay_result_content_size(l.result, &env, &w, &h));
  EXPECT_EQ(glay_unit_to_raw(w), px(300));
  EXPECT_EQ(glay_unit_to_raw(h), px(50));
  EXPECT_FALSE(glay_result_content_size(nullptr, &env, &w, &h));
  EXPECT_FALSE(glay_result_content_size(l.result, nullptr, &w, &h));
  EXPECT_FALSE(glay_result_content_size(l.result, &env, nullptr, &h));
  EXPECT_FALSE(glay_result_content_size(l.result, &env, &w, nullptr));
}
