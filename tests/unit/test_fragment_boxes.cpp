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


// `continue: fragments` and `::nth-fragment()` (CSS Overflow 5, "Fragmented Overflow"; design.md section 21, "Fragment boxes"). No browser
// has them: every length is worked by hand from the text. Text is set in Ahem at 10px, every glyph a 10px square and every line 10px high.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

const std::string kBase = "body{margin:0;font:10px/10px Ahem;orphans:1;widows:1} p{margin:0} #a{continue:fragments}";

struct Seen {
  Page p;
  Context cx;
  GLAY_LayoutResult * r = nullptr;
  explicit Seen(const std::string & body, const std::string & sheet = "", bool strict = true, bool quirks = false) : p(body, kBase + sheet, quirks), cx(p, strict, quirks ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS) {
    layout();
  }
  void layout(double width = 1280) {
    GLAY_Environment e = viewport(width);
    GLAY_Error err{};
    glay_layout_result_unref(r);
    r = nullptr;
    EXPECT_EQ(glay_context_layout(cx.c, &e, &r, &err), GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
  }
  Seen(const Seen &) = delete;
  Seen & operator=(const Seen &) = delete;
  ~Seen() {
    glay_layout_result_unref(r);
  }
  // What is seen of `#id`, or of its pseudo-element, `x,y wxh` for each of its fragments but a flow's, and the text of the lines in it, `|` after each.
  std::string of(const std::string & id, GLAY_Pseudo pseudo = GLAY_PSEUDO_NONE) const {
    std::string out;
    if (!r) {
      return "none";
    }
    walk(glay_layout_result_fragment(r), 0, 0, p.el(("#" + id).c_str()), pseudo, false, out);
    return out;
  }
  // The same of the root element.
  std::string root() const {
    std::string out;
    if (r) {
      walk(glay_layout_result_fragment(r), 0, 0, p.el("html"), GLAY_PSEUDO_NONE, false, out);
    }
    return out;
  }
  // The area the viewport scrolls over.
  std::string area() const {
    const GLAY_LogicalRect a = glay_fragment_overflow(glay_layout_result_fragment(r));
    return px(a.offset.inline_offset) + "," + px(a.offset.block_offset) + " " + px(a.size.inline_size) + "x" + px(a.size.block_size);
  }
  // Where the floats of each line-clamp container are clipped, from its start.
  std::string clipped() const {
    std::string out;
    edges(glay_layout_result_fragment(r), out);
    return out;
  }
  // The box of the first fragment of `#id`.
  const GLAY_Box * box(const std::string & id) const {
    return r ? find(glay_layout_result_fragment(r), p.el(("#" + id).c_str())) : nullptr;
  }

private:
  static void edges(const GLAY_Fragment * f, std::string & out) {
    GLAY_Unit at;
    if (glay__fragment_clamp_edge(f, &at)) {
      out += px(at) + ";";
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      edges(glay_fragment_child(f, i), out);
    }
  }
  static const GLAY_Box * find(const GLAY_Fragment * f, const void * node) {
    const GLAY_Box * b = glay_fragment_box(f);
    const GLAY_Box * found = b && !glay_box_anonymous(b) && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE ? b : nullptr;
    for (size_t i = 0; !found && i < glay_fragment_child_count(f); i++) {
      found = find(glay_fragment_child(f, i), node);
    }
    return found;
  }
  static std::string px(GLAY_Unit u) {
    return num(glay_unit_to_px(u));
  }
  static void walk(const GLAY_Fragment * f, double x, double y, const void * node, GLAY_Pseudo pseudo, bool in, std::string & out) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      const GLAY_Box * b = glay_fragment_box(k);
      const GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      const double kx = x + glay_unit_to_px(o.inline_offset), ky = y + glay_unit_to_px(o.block_offset);
      if (glay_fragment_child_suppressed(f, i)) {
        continue;
      }
      const bool self = b && !glay_box_anonymous(b) && glay_box_node(b) == node && glay_box_pseudo(b) == pseudo;
      if (self) {
        const GLAY_LogicalSize s = glay_fragment_size(k);
        out += (out.empty() ? "" : " ") + num(kx) + "," + num(ky) + " " + px(s.inline_size) + "x" + px(s.block_size) + " ";
      }
      if (!b && in) {
        const char * t = nullptr;
        if (const GLAYINLINE_Line * l = glay__inline_fragment_line(k, &t, nullptr)) {
          std::string text(t + l->start, l->end - l->start);
          while (!text.empty() && (text.back() == ' ' || text.back() == '\n')) {
            text.pop_back();
          }
          for (size_t at; (at = text.find("\xE2\x80\xA6")) != std::string::npos;) {
            text.replace(at, 3, "~");
          }
          std::string plain;
          for (char c : text) {
            plain += (static_cast<unsigned char>(c) < 0x80 && c != '\n') ? std::string(1, c) : "";
          }
          out += plain + "|";
        }
      }
      walk(k, kx, ky, node, pseudo, in || self, out);
    }
  }
  static std::string num(double v) {
    std::string s = std::to_string(v);
    s.erase(s.find_last_not_of('0') + 1);
    if (s.back() == '.') {
      s.pop_back();
    }
    return s;
  }
};

struct Row {
  std::string style, inner, want;
};

void rows(const std::vector<Row> & all, const std::string & sheet = "") {
  for (const Row & k : all) {
    const Seen r("<div id=a style='" + k.style + "'>" + k.inner + "</div><p id=z></p>", sheet);
    EXPECT_EQ(r.of("a"), k.want) << k.style << " " << k.inner << " " << sheet;
  }
}

} // namespace

// "Any overflow that would cause that fragmentation container to fragment causes another fragment box created as a next sibling".
TEST(FragmentBoxes, OverflowMakesTheNextBox) {
  rows({
      {"width:100px;height:20px", "A<br>B<br>C", "0,0 100x20 A|B| 0,20 100x20 C|"},
      {"width:100px;height:20px", "A<br>B", "0,0 100x20 A|B|"},
      {"width:100px;height:20px", "", "0,0 100x20 "},
      {"width:100px", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;max-height:20px", "A<br>B<br>C", "0,0 100x20 A|B| 0,20 100x10 C|"},
      {"width:100px;min-height:20px", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;height:10px", "A<br>B<br>C<br>D<br>E", "0,0 100x10 A| 0,10 100x10 B| 0,20 100x10 C| 0,30 100x10 D| 0,40 100x10 E|"},
      // Its edges are each box's: no box is a part of another.
      {"width:100px;height:20px;padding:5px;border:1px solid;margin:4px", "A<br>B<br>C", "4,4 112x32 A|B| 4,40 112x32 C|"},
      {"width:100px;height:20px", "<p>A</p><p>B</p><p>C</p>", "0,0 100x20 A|B| 0,20 100x20 C|"},
      {"width:100px;height:30px;widows:2", "A<br>B<br>C<br>D", "0,0 100x30 A|B| 0,30 100x30 C|D|"},
      // What no break divides overflows the box it is in, which is no box more.
      {"width:100px;height:20px", "<p style=\"height:30px;break-inside:avoid\">A</p><p>B</p>", "0,0 100x20 A| 0,20 100x20 B|"},
      {"width:100px;height:5px", "A<br>B", "0,0 100x5 A| 0,5 100x5 B|"},
      {"width:100px;height:0", "A<br>B", "0,0 100x0 A| 0,0 100x0 B|"},
  });
}

// What comes after the element comes after its last box, and each box is placed as a box of the element is.
TEST(FragmentBoxes, TheBoxesAreSiblings) {
  const Seen blocks("<div id=a style='width:50px;height:10px;margin:3px'>A<br>B</div><p id=z>Z</p>");
  EXPECT_EQ(blocks.of("a"), "3,3 50x10 A| 3,16 50x10 B|");
  EXPECT_EQ(blocks.of("z"), "0,29 1280x10 Z|");
  rows({
      {"float:left;width:50px;height:10px", "A<br>B<br>C", "0,0 50x10 A| 50,0 50x10 B| 100,0 50x10 C|"},
      {"display:inline-block;width:50px;height:10px", "A<br>B<br>C", "0,0 50x10 A| 50,0 50x10 B| 100,0 50x10 C|"},
      {"position:absolute;width:50px;height:10px", "A<br>B", "0,0 50x10 A| 0,0 50x10 B|"},
  });
  // The boxes share a flex container's line, so how wide they are depends on how many there are: one holds two words, two hold one each, and
  // three hold all of them.
  const Seen flex("<div style='display:flex;width:300px'><div id=a style='flex:1;height:10px'>AAAAAAAAAA BBBBBBBBBB CCCCCCCCCC</div></div>");
  EXPECT_EQ(flex.of("a"), "0,0 100x10 AAAAAAAAAA| 100,0 100x10 BBBBBBBBBB| 200,0 100x10 CCCCCCCCCC|");
}

// "Every fragment box is a fragmentation container": forced breaks of a region end one, and `max-lines` does.
TEST(FragmentBoxes, ForcedBreaksMakeTheNextBox) {
  const char * const values[][2] = {{"region", "x"}, {"always", "x"}, {"all", "x"}, {"column", ""}, {"page", ""}, {"avoid-region", ""}};
  for (const auto & v : values) {
    const Seen r("<div id=a style='width:100px'><p>A</p><p style='break-before:" + std::string(v[0]) + "'>B</p></div>");
    EXPECT_EQ(r.of("a"), *v[1] ? "0,0 100x10 A| 0,10 100x10 B|" : "0,0 100x20 A|B|") << v[0];
  }
  rows({
      {"width:100px;max-lines:2", "A<br>B<br>C<br>D<br>E", "0,0 100x20 A|B| 0,20 100x20 C|D| 0,40 100x10 E|"},
      {"width:100px;height:30px;max-lines:2", "A<br>B<br>C", "0,0 100x30 A|B| 0,30 100x30 C|"},
      {"width:100px;height:10px;max-lines:2", "A<br>B", "0,0 100x10 A| 0,10 100x10 B|"},
  });
}

// "If the 1-based number of the fragment box matches that ::nth-fragment() pseudo-element".
TEST(FragmentBoxes, EachHasTheStyleOfItsNumber) {
  const char * const five = "A<br>B<br>C<br>D<br>E";
  rows({{"", five, "0,0 100x10 A| 0,10 100x20 B|C| 0,30 100x20 D|E|"}}, "#a{width:100px;height:20px} #a::nth-fragment(1){height:10px}");
  rows({{"", five, "0,0 100x10 A| 7,10 50x20 B|C| 0,30 100x10 D| 7,40 50x20 E|"}},
      "#a{width:100px;height:10px} #a::nth-fragment(2n){height:20px;width:50px;margin-left:7px}");
  // The first with three lines and the rest as high as they are, and as wide as they are.
  rows({{"", five, "0,0 100x30 A|B|C| 0,30 60x20 D|E|"}}, "#a{width:60px} #a::nth-fragment(1){max-lines:3;width:100px}");
  // One beside the others.
  rows({{"", five, "0,0 50x20 A|B| 50,0 1230x30 C|D|E|"}}, "#a::nth-fragment(1){float:left;width:50px;height:20px} #a{display:flow-root}");
}

// "Then that fragment box is the last fragment": it is a box as the element would have without the value.
TEST(FragmentBoxes, OneThatDoesNotContinueIsTheLast) {
  const char * const five = "A<br>B<br>C<br>D<br>E";
  for (const char * value : {"normal", "overflow"}) {
    rows({{"", five, "0,0 100x10 A| 0,10 100x10 B|C|D|E|"}},
        "#a{width:100px;height:10px} #a::nth-fragment(2){continue:" + std::string(value) + "}");
    rows({{"", five, "0,0 100x10 A| 0,10 100x40 B|C|D|E|"}},
        "#a{width:100px;height:10px} #a::nth-fragment(2){height:auto;continue:" + std::string(value) + "}");
  }
  // "Overriding 'continue' on the first fragment does not cause the fragment box not to exist".
  rows({{"", five, "0,0 100x10 A|B|C|D|E|"}}, "#a{width:100px;height:10px} #a::nth-fragment(1){continue:normal}");
  rows({{"", five, "0,0 100x10 A| 0,10 100x20 B|C|"}}, "#a{width:100px;height:10px} #a::nth-fragment(2){continue:discard;height:20px}");
  rows({{"", five, "0,0 100x10 A| 0,10 100x20 B|C|"}}, "#a{width:100px;height:10px} #a::nth-fragment(2){continue:discard;height:auto;max-lines:2}");
  // It is there only where something is left for it.
  rows({{"", "A<br>B", "0,0 100x20 A|B|"}}, "#a{width:100px;height:20px} #a::nth-fragment(2){continue:normal}");
}

// What is after the last box is nowhere. A containing block that goes on there ends with a last box that discards it, and else has the rest too.
TEST(FragmentBoxes, PositionedBoxesOfWhatNoBoxHolds) {
  const std::string base = "#a{width:100px;height:10px} #z{position:absolute;left:0;width:5px;height:4px}";
  const std::string lines = "A<br>B<br>C<br>D<br>E", z = "<i id=z></i>";
  const std::string discards = "#a::nth-fragment(2){continue:discard;height:20px}", none = "#a::nth-fragment(n+3){display:none}";
  const std::string all[][4] = {{discards, z + lines, "bottom:0", "0,26 5x4 "}, {discards, z + lines, "bottom:22px", "0,4 5x4 "}, {discards, lines + z, "bottom:22px", ""},
      {none, z + lines, "bottom:0", ""}, {none, z + lines, "bottom:32px", "0,14 5x4 "}, {none, lines + z, "bottom:32px", "0,14 5x4 "}, {none, lines + z, "top:12px", "0,12 5x4 "}};
  for (const auto & k : all) {
    const Seen r("<div id=a><div style='position:relative'>" + k[1] + "</div></div>", base + k[0] + "#z{" + k[2] + "}");
    EXPECT_EQ(r.of("z"), k[3]) << k[0] << " " << k[1] << " " << k[2];
  }
}

// "display: none ... causes the fragment box with that index not to be generated. However ... it still counts ... it does not contain any content."
TEST(FragmentBoxes, OneThatIsNotDisplayedCounts) {
  const char * const three = "A<br>B<br>C";
  const std::string base = "#a{width:100px;height:10px}";
  rows({{"", three, "0,0 100x10 A| 5,10 100x10 B| 0,20 100x10 C|"}}, base + "#a::nth-fragment(2){display:none} #a::nth-fragment(3){margin-left:5px}");
  rows({{"", three, "5,0 100x10 A| 0,10 100x10 B| 0,20 100x10 C|"}}, base + "#a::nth-fragment(1){display:none} #a::nth-fragment(2){margin-left:5px}");
  rows({{"", three, "0,0 100x10 A| 0,10 100x10 B| 0,20 100x10 C|"}}, base + "#a::nth-fragment(n+2){display:none} #a::nth-fragment(40n){display:block}" "#a::nth-fragment(1){display:block}");
  // None at all, or none from some number on: there is no box for the rest.
  rows({{"", three, ""}}, base + "#a::nth-fragment(n){display:none}");
  rows({{"", three, "0,0 100x10 A| 0,10 100x10 B|"}}, base + "#a::nth-fragment(n+3){display:none}");
  rows({{"", three, "0,0 100x10 A|"}}, base + "#a::nth-fragment(2){display:none;continue:normal}");
}

// The element's content is one flow through its boxes, with its pseudo-elements in it once.
TEST(FragmentBoxes, TheContentIsOne) {
  const std::string base = "#a{width:100px;height:10px}";
  rows({{"", "A<br>B", "0,0 100x10 xA| 0,10 100x10 By|"}}, base + "#a::before{content:'x'} #a::after{content:'y'}");
  rows({{"", "", "0,0 100x10 x| 0,10 100x10 y|"}}, base + "#a::before{content:'x';display:block} #a::after{content:'y';display:block}");
  rows({{"", "<p id=q>A<br>B</p>", "0,0 100x10 A| 0,10 100x10 B|"}}, base);
  rows({{"", "A<br>B", "0,0 100x10 1. A| 0,10 100x10 B|"}}, base + "#a{display:list-item;list-style:decimal inside}");
  // Its counters are the element's, once.
  rows({{"", "<p></p><i></i><br><i></i>", "0,0 100x10 1| 0,10 100x10 1|"}}, base + "#a{counter-increment:k} i::before{content:counter(k);font-style:normal}");
  const Seen all("<div id=a style='height:10px;counter-increment:k'>A<br>B<br>C</div><p id=z></p>", "body{counter-reset:k} #z::before{content:counter(k)}");
  EXPECT_EQ(all.of("z"), "0,30 1280x10 1|") << "it is counted once";
  const Seen after("<div id=a style='height:10px;counter-reset:k 3'>A<br>B<br>C</div><p id=z></p>", "#z::before{content:counter(k)}");
  EXPECT_EQ(after.of("z"), "0,30 1280x10 3|") << "the element's following siblings are in the scope of its counter";
}

// `::first-line` and `::first-letter` of the element are of its first formatted line, which is in the first box.
TEST(FragmentBoxes, TheFirstLineIsTheElements) {
  const std::string base = "#a{width:100px;height:20px}";
  rows({{"", "A<br>B<br>C", "0,0 100x20 A| 0,20 100x20 B|C|"}}, base + "#a::first-line{font-size:20px;line-height:20px}");
  rows({{"", "AB<br>C<br>D", "0,0 100x20 AB| 0,20 100x20 C|D|"}}, base + "#a::first-letter{font-size:20px;line-height:20px}");
}

// Nothing makes a fragment box the containing block of what is positioned in it but its style, as with any box.
TEST(FragmentBoxes, PositionedBoxes) {
  const Seen r("<div style='position:relative;padding:20px;width:100px'><div id=a style='width:50px;height:20px'>"
               "<p id=b style='position:absolute;right:0;top:0;width:5px;height:5px'></p>A<br>B<br>C</div></div>", "", false);
  EXPECT_EQ(r.of("a"), "20,20 50x20 A|B| 20,40 50x20 C|");
  EXPECT_EQ(r.of("b"), "135,0 5x5 ");
  // From a later box too: it is placed in what contains them all, or where it would have been in its box.
  const Seen later("<div style='position:relative;padding:20px;width:100px'><div id=a style='width:50px;height:20px'>A<br>B<br>C"
                   "<p id=b style='position:absolute;right:0;top:0;width:5px;height:5px'></p><p id=c style='position:absolute;width:5px;height:5px'></p></div></div>");
  EXPECT_EQ(later.of("a"), "20,20 50x20 A|B| 20,40 50x20 C|");
  EXPECT_EQ(later.of("b"), "135,0 5x5 ");
  EXPECT_EQ(later.of("c"), "20,50 5x5 ");
}

// "Fragment boxes may themselves be broken (due to fragmentation in a fragmentation context outside of them, such as pages, columns, or other
// fragment boxes); such breaking leads to fragments of the same fragment box": its number stays, and so does what is in it.
TEST(FragmentBoxes, ABoxIsDividedAsAnyOther) {
  const std::string inner = "<div id=b style='continue:fragments;height:10px'>A<br>B<br>C</div>";
  const Seen in("<div id=a style='width:100px;height:20px'>" + inner + "</div>");
  EXPECT_EQ(in.of("a"), "0,0 100x20 A|B| 0,20 100x20 C|");
  EXPECT_EQ(in.of("b"), "0,0 100x10 A| 0,10 100x10 B| 0,20 100x10 C|");
  // How many the inner has is found with more than it needs, some of which need boxes of the outer that go again.
  for (int lines = 1; lines <= 24; lines++) {
    std::string text, a, b;
    for (int i = 0; i < lines; i++) {
      const std::string line(1, static_cast<char>('A' + i));
      text += (i ? "<br>" : "") + line;
      a += (i % 3 ? "" : (i ? " 0," : "0,") + std::to_string(i * 10) + " 100x30 ") + line + "|";
      b += (i ? " 0," : "0,") + std::to_string(i * 10) + " 100x10 " + line + "|";
    }
    const Seen r("<div id=a style='width:100px;height:30px'><div id=b style='continue:fragments;height:10px'>" + text + "</div></div>");
    EXPECT_EQ(r.of("a"), a) << lines;
    EXPECT_EQ(r.of("b"), b) << lines;
    const Seen within("<div id=a style='width:100px;height:30px'><div><div><div id=b style='continue:fragments;height:10px'>" + text + "</div></div></div></div>");
    EXPECT_EQ(within.of("a"), a) << lines;
    EXPECT_EQ(within.of("b"), b) << lines;
    // Later boxes that are higher.
    const Seen high("<div id=a style='width:100px;height:10px'><div id=b style='continue:fragments;height:10px'>" + text + "</div></div>",
        "#b::nth-fragment(n+" + std::to_string(lines + 1) + "){height:90px}");
    EXPECT_EQ(high.of("b"), b) << lines;
    EXPECT_EQ(high.of("a"), b) << lines;
  }
  const std::string columns = "<div style='columns:4;column-gap:0;column-fill:auto;width:400px;height:30px'><div id=a style='height:50px'>A<br>B<br>C<br>D<br>E<br>F<br>G<br>H</div></div>";
  // Five lines in the first, and three in the second, which has 40px left after its first line.
  EXPECT_EQ(Seen(columns).of("a"), "0,0 100x30 A|B|C| 100,0 100x20 D|E| 100,20 100x10 F| 200,0 100x30 G|H| 300,0 100x10 ");
  EXPECT_EQ(Seen(columns, "#a::nth-fragment(2){margin-left:5px}").of("a"), "0,0 100x30 A|B|C| 100,0 100x20 D|E| 105,20 95x10 F| 205,0 95x30 G|H| 305,0 95x10 ");
  // Boxes of 30px that columns of 20 divide, in a box that has them.
  EXPECT_EQ(Seen("<div style='columns:3;column-gap:0;column-fill:auto;width:300px;height:20px'><div id=a style='height:30px'>A<br>B<br>C<br>D</div></div>").of("a"),
      "0,0 100x20 A|B| 100,0 100x10 C| 100,10 100x10 D| 200,0 100x20 ");
}

// "If the fragment box is also a multi-column box any content that would lead to the creation of overflow columns instead is flown into an
// additional fragment box."
TEST(FragmentBoxes, WithColumns) {
  rows({
      {"width:100px;height:20px;columns:2;column-gap:0", "A<br>B<br>C<br>D<br>E", "0,0 100x20 A|B|C|D| 0,20 100x20 E|"},
      {"width:100px;height:20px;columns:2;column-gap:0", "A<br>B<br>C<br>D", "0,0 100x20 A|B|C|D|"},
      {"width:100px;columns:2;column-gap:0", "A<br>B<br>C<br>D", "0,0 100x20 A|B|C|D|"},
      {"width:100px;height:20px;columns:2;column-gap:0", "<p>A</p><p style='break-before:region'>B</p>", "0,0 100x20 A| 0,20 100x20 B|"},
      {"width:100px;height:20px;columns:2;column-gap:0", "<p>A</p><p style='break-before:column'>B</p><p style='break-before:column'>C</p>", "0,0 100x20 A|B| 0,20 100x20 C|"},
  });
  rows({{"width:100px;height:20px", "A<br>B<br>C<br>D<br>E<br>F<br>G", "0,0 100x20 A|B| 0,20 100x20 C|D|E|F| 0,40 100x20 G|"}}, "#a::nth-fragment(2){columns:2;column-gap:0}");
  // The last box, which does not go on, has its overflow columns.
  rows({{"width:100px;height:20px", "A<br>B<br>C<br>D<br>E<br>F<br>G", "0,0 100x20 A|B| 0,20 100x20 C|D|E|F|G|"}}, "#a::nth-fragment(2){columns:2;column-gap:0;continue:normal}");
}

// How many boxes there are is found by laying out, from one each time: twice as many until nothing is left over, and between those.
TEST(FragmentBoxes, TheWorkIsBounded) {
  std::string inner;
  for (int i = 0; i < 1000; i++) {
    inner += "A<br>";
  }
  const Seen r("<div id=a style='height:10px'>" + inner + "</div>");
  EXPECT_LE(glay_context_stats(r.cx.c).box_builds, 16u);
}

// More of them than the limit is an error, and never some of them.
TEST(FragmentBoxes, TheLimitIsNamed) {
  Page p("<div id=a style='height:10px'>A<br>B<br>C<br>D<br>E</div>", kBase);
  for (const uint64_t most : {4, 5}) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    GLAY_Limits limits{};
    limits.max_fragmentainers = most;
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(c, &env, &res, &e), most == 5 ? GLAY_OK : GLAY_ERR_LIMIT);
    EXPECT_STREQ(e.field, most == 5 ? nullptr : "max_fragmentainers");
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

// Another environment is laid out as a fresh document is in it, with more boxes and with fewer.
TEST(FragmentBoxes, AnotherWidth) {
  const std::string body = "<div style='display:flex'><div id=a style='flex:1;height:20px'>AAAA BBBB CCCC DDDD EEEE FFFF GGGG HHHH</div></div>";
  Seen r(body);
  for (const double width : {60, 1280, 130, 90, 200, 45, 1280}) {
    r.layout(width);
    Seen fresh(body);
    fresh.layout(width);
    EXPECT_EQ(r.of("a"), fresh.of("a")) << width;
  }
}

// A change is laid out as a fresh document is.
TEST(FragmentBoxes, AChangeIsLaidOutAnew) {
  Seen r("<div id=a>A<br>B<br>C<p id=b>D<br>E</p></div>", "#a{width:100px;height:20px} #a::nth-fragment(2){margin-left:7px}");
  const std::string all = "0,0 100x20 A|B| 7,20 100x20 C|D| 0,40 100x20 E|";
  EXPECT_EQ(r.of("a"), all);
  r.layout();
  EXPECT_EQ(r.of("a"), all) << "nothing changed";
  const std::string styles[][3] = {{"#b", "display:none", "0,0 100x20 A|B| 7,20 100x20 C|"}, {"#a", "height:10px", "0,0 100x10 A| 7,10 100x10 B| 0,20 100x10 C|"},
      {"#b", "", "0,0 100x10 A| 7,10 100x10 B| 0,20 100x10 C| 0,30 100x10 D| 0,40 100x10 E|"}, {"#a", "continue:normal", "0,0 100x20 A|B|C|D|E|"},
      {"#a", "height:80px", "0,0 100x80 A|B|C|D|E|"}, {"#a", "", all}};
  for (const auto & s : styles) {
    GLAY_Change change = {r.p.el(s[0].c_str()), GLAY_CHANGE_STYLE};
    ASSERT_EQ(gmark_tree_element_set_attribute(r.p.el(s[0].c_str()), nullptr, nullptr, "style", s[1].c_str(), s[1].size()), GMARK_TREE_OK);
    r.p.sync();
    ASSERT_EQ(glay_context_changed(r.cx.c, &change, 1, nullptr), GLAY_OK);
    r.layout();
    EXPECT_EQ(r.of("a"), s[2]) << s[0] << " " << s[1];
  }
}

// One that is of a fragment box alone: the element's own style is what it was.
TEST(FragmentBoxes, AChangeOfOneBox) {
  const char * const all[][3] = {{"A<br>B", "0,0 100x10 A| 0,10 100x10 B|", "0,0 100x10 A| 9,10 100x10 B|"}, {"A", "0,0 100x10 A|", "4,0 100x10 A|"}};
  for (const auto & k : all) {
    Seen r("<div id=w><div id=a>" + std::string(k[0]) + "</div></div>",
        "#a{width:100px;height:10px} .k #a::nth-fragment(2){margin-left:9px}" + std::string(k[0][1] ? "" : " .k #a::nth-fragment(1){margin-left:4px}"));
    EXPECT_EQ(r.of("a"), k[1]);
    GLAY_Change change = {r.p.el("#w"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(gmark_tree_element_set_attribute(r.p.el("#w"), nullptr, nullptr, "class", "k", 1), GMARK_TREE_OK);
    r.p.sync();
    ASSERT_EQ(glay_context_changed(r.cx.c, &change, 1, nullptr), GLAY_OK);
    r.layout();
    EXPECT_EQ(r.of("a"), k[2]);
  }
}

// Without the callback for the styles of what is in fragment boxes, one whose contents have others than the element's have is refused for the caller.
// Of a pseudo-element that nothing is declared for the tree may have none: the text's is compared by itself.
TEST(FragmentBoxes, ATreeWithoutTheirStyles) {
  static const GLAY_StyledTree * of;
  Page p("<div id=a>a</div>", kBase + "#a::nth-fragment(1){color:red}");
  of = p.t();
  for (const bool has : {false, true}) {
    GLAY_StyledTree bare = *of;
    bare.style = [](void * user, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
      if (pseudo == GLAY_PSEUDO_NONE) {
        return of->style(user, n, pseudo, out, version, error);
      }
      *out = nullptr;
      *version = 0;
      return GLAY_OK;
    };
    bare.fragments_alike = nullptr;
    if (!has) {
      bare.style_in_fragments = nullptr;
    }
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = &bare;
    o.registry = registry();
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(c, &env, &res, &e), has ? GLAY_OK : GLAY_ERR_UNSUPPORTED);
    EXPECT_STREQ(e.field, has ? nullptr : "style_in_fragments");
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

// "Must inherit from the fragment box's style ... rather than directly from the element": what is in a box has the styles it has there, and goes
// on in the next box with those it has in that one.
TEST(FragmentBoxes, WhatIsInABoxInheritsFromIt) {
  const std::string base = "#a{width:100px;height:20px}", big = "{font-size:20px;line-height:20px}";
  const std::string first = base + "#a::nth-fragment(1)" + big, second = base + "#a::nth-fragment(2)" + big;
  rows({{"", "A<br>B<br>C<br>D", "0,0 100x20 A| 0,20 100x20 B|C| 0,40 100x20 D|"},
           {"", "<p>A</p><p>B<br><i>C</i></p><p>D</p>", "0,0 100x20 A| 0,20 100x20 B|C| 0,40 100x20 D|"},
           // A line that goes on is as long as the letters of its box let it be.
           {"", "AAAA BBBB CCCC DDDD", "0,0 100x20 AAAA| 0,20 100x20 BBBB CCCC|DDDD|"},
           {"", "<p>AAAA <i>BBBB</i> <i>CCCC DDDD</i></p>", "0,0 100x20 AAAA| 0,20 100x20 BBBB CCCC|DDDD|"},
           {"", "A", "0,0 100x20 A|"}}, first);
  rows({{"", "A<br>B<br>C<br>D<br>E", "0,0 100x20 A|B| 0,20 100x20 C| 0,40 100x20 D|E|"}}, second);
  // Any two that are alike show the same boxes of the content, others between them or not.
  rows({{"", "A<br>B<br>C<br>D<br>E<br>F<br>G", "0,0 100x20 A| 0,20 100x20 B|C| 0,40 100x20 D| 0,60 100x20 E|F| 0,80 100x20 G|"}},
      base + "#a::nth-fragment(odd)" + big);
  // Three that differ.
  rows({{"", "A<br>B<br>C<br>D<br>E<br>F<br>G<br>H", "0,0 100x20 A|B| 0,20 100x20 C| 0,40 100x20 D|E|F|G| 0,60 100x20 H|"}},
      base + "#a::nth-fragment(2)" + big + "#a::nth-fragment(3){font-size:5px;line-height:5px}");
  // The last takes the rest, and one that is not displayed holds nothing.
  rows({{"", "A<br>B<br>C<br>D", "0,0 100x20 A|B| 0,20 100x40 C|D|"}},
      base + "#a::nth-fragment(2){font-size:20px;line-height:20px;continue:normal;height:auto}");
  rows({{"", "A<br>B<br>C<br>D", "0,0 100x20 A|B| 0,20 100x20 C|D|"}}, second + "#a::nth-fragment(2){display:none}");
  rows({{"", "A<br>B", "0,0 100x20 A|B|"}}, first + "#a::nth-fragment(1){display:none}");
  // What is not inherited goes to what asks for it.
  const Seen r("<div id=a><p id=q>A<br>B<br>C</p></div>", base + "#a::nth-fragment(2){margin-left:7px} p{margin-left:inherit}");
  EXPECT_EQ(r.of("q"), "0,0 100x20 A|B| 14,20 93x10 C|");
}

// "Styling inside fragments": a rule with `::nth-fragment()` before its subject is for what is in that box, however deep.
TEST(FragmentBoxes, RulesForWhatIsInABox) {
  const std::string base = "#a{width:100px;height:20px}", text = "<div id=a><section><p id=q>A<br>B<br>C<br>D<br>E</p></section></div>";
  const auto q = [&](const std::string & css) { return Seen(text, base + css).of("q"); };
  EXPECT_EQ(q("#a::nth-fragment(1) p{margin-left:5px}"), "5,0 95x20 A|B| 0,20 100x20 C|D| 0,40 100x10 E|");
  EXPECT_EQ(q("#a::nth-fragment(2) p{margin-left:5px}"), "0,0 100x20 A|B| 5,20 95x20 C|D| 0,40 100x10 E|");
  EXPECT_EQ(q("#a::nth-fragment(n+2) p{margin-left:5px}"), "0,0 100x20 A|B| 5,20 95x20 C|D| 5,40 95x10 E|");
  EXPECT_EQ(q("#a::nth-fragment(2) section p{line-height:20px}"), "0,0 100x20 A|B| 0,20 100x20 C| 0,40 100x20 D|E|");
  EXPECT_EQ(q("#a::nth-fragment(9) p{margin-left:5px}"), "0,0 100x20 A|B| 0,20 100x20 C|D| 0,40 100x10 E|");
  // "The only CSS properties applied ... are those that apply to the ::first-letter pseudo-element".
  EXPECT_EQ(q("#a::nth-fragment(2) p{display:none;width:9px;padding-left:5px}"), "0,0 100x20 A|B| 0,20 100x20 C|D| 0,40 100x10 E|");
  // Its pseudo-elements too, and a `details` inherits through its slot.
  EXPECT_EQ(Seen("<div id=a><p>A</p><p>B</p><p id=q>C</p></div>", base + "p::before{content:'x';float:left} #a::nth-fragment(2) p::before{margin-left:5px}")
                .of("q", GLAY_PSEUDO_BEFORE), "5,20 10x10 x|");
  rows({{"", "<details open><summary>A</summary>B<br>C<br>D</details>", "0,0 100x20 A| 0,20 100x20 B|C| 0,40 100x20 D|"}},
      base + "summary{list-style:none} #a::nth-fragment(1) details{font-size:20px;line-height:20px}");
}

// Its lines are what they would be in a box of that style: their direction, their first line and what is on it, and white space in an element
// without a box.
TEST(FragmentBoxes, LinesInABoxOfAnotherStyle) {
  const std::string base = "#a{width:100px;height:20px}", big = "#a::nth-fragment(2){font-size:20px;line-height:20px}";
  const auto of = [&](const std::string & id, const std::string & body, const std::string & css) { return Seen("<div id=a>" + body + "</div>", base + css).of(id); };
  EXPECT_EQ(of("b", "A<br>B<br><b id=b style='display:inline-block;width:1em'>C</b>", big), "0,20 20x20 C|");
  EXPECT_EQ(of("b", "<p>A<br>B</p><p><b id=b style='display:inline-block;width:1em'>C</b></p>", "#a::nth-fragment(2){direction:rtl;text-align:left}"), "90,20 10x10 C|") << "from the right";
  // The first line's style is made from the block's, which is that of the box it is in.
  EXPECT_EQ(of("a", "<p>A<br>B</p><p>CCCC CCCC DD</p>", big + "p::first-line{font-size:.5em}"), "0,0 100x20 A|B| 0,20 100x20 CCCC CCCC| 0,40 100x20 DD|");
  EXPECT_EQ(of("a", "<p>A<br>B</p><p><b>CCCC CCCC DD</b></p>", "p::first-line{font-size:5px} #a::nth-fragment(2) b{font-size:20px;line-height:10px}"),
      "0,0 100x20 A|B| 0,20 100x20 CCCC| 0,40 100x20 CCCC DD|") << "a line of it is 13px high";
  EXPECT_EQ(of("a", "<p>A<br>B</p><p><u style='display:contents'>C  D</u></p>", "#a::nth-fragment(2){white-space:pre}"), "0,0 100x20 A|B| 0,20 100x20 C  D|");
  EXPECT_EQ(of("b", "A<br>B<br><u style='display:contents'><b id=b style='display:inline-block;width:1em'>C</b></u>", big), "0,20 20x20 C|");
  EXPECT_EQ(of("b", "<p>A<br>B</p><b id=b style='float:right;width:1em'>C</b>", big), "80,20 20x20 C|");
}

// The content is counted once, whichever of its boxes are shown.
TEST(FragmentBoxes, CountersInBoxesOfOtherStyles) {
  const std::string base = "#a{width:100px;height:20px} #a::nth-fragment(1){font-size:20px;line-height:20px} p{counter-increment:k} p::before{content:counter(k)}";
  const std::string three = "<div id=a><p></p><p></p><p></p></div><p id=z></p>";
  const auto two = [&](const std::string & css, const std::string & body) {
    const Seen r(body, base + css);
    return r.of("a") + "/" + r.of("z");
  };
  EXPECT_EQ(two("", three), "0,0 100x20 1| 0,20 100x20 2|3|/0,40 1280x10 1|") << "the first makes one, for its siblings";
  EXPECT_EQ(two("body{counter-reset:k 4}", three), "0,0 100x20 5| 0,20 100x20 6|7|/0,40 1280x10 8|");
  EXPECT_EQ(two("#a{counter-reset:k}", three), "0,0 100x20 1| 0,20 100x20 2|3|/0,40 1280x10 4|");
  EXPECT_EQ(two("body{counter-reset:reversed(k)} p{counter-increment:k -1}", three), "0,0 100x20 4| 0,20 100x20 3|2|/0,40 1280x10 1|");
  EXPECT_EQ(two("section{counter-reset:k} p::before{content:counters(k,'.')}", "<div id=a><section><p></p><p></p><p></p></section></div><p id=z></p>"),
      "0,0 100x20 1| 0,20 100x20 2|3|/0,40 1280x10 1|") << "one instance, though it is made twice";
  // Quotes are as deep as they are there.
  EXPECT_EQ(two("p::before{content:open-quote} p{quotes:'a' 'b' 'c' 'd' 'e' 'f'}", three), "0,0 100x20 a| 0,20 100x20 c|e|/0,40 1280x10 e|");
  // A list's numbers, and one that asks for text before the end of the walk.
  EXPECT_EQ(Seen("<ol id=a><li>A<li>B<li>C</ol>", "ol{list-style-position:inside;padding:0;margin:0}" + base).of("a"), "0,0 100x20 1. A| 0,20 100x20 2. B|3. C|");
}

// What a later box's contents are made of has the styles of that box, whatever way it comes to them.
TEST(FragmentBoxes, EveryWayToAStyleOfALaterBox) {
  const std::string base = "#a{width:100px;height:10px} ";
  const auto of = [&](const std::string & body, const std::string & css, const char * id = "a") { return Seen("<div id=a>" + body + "</div>", base + css).of(id); };
  // The boxes of a first line are copies.
  const std::string first = "<p>A</p><p>B<i id=q>C</i></p>", small = "#a::nth-fragment(2) i{font-size:5px} ";
  EXPECT_EQ(of(first, small + "p::first-line{color:red}", "q"), of(first, small, "q"));
  EXPECT_NE(of(first, small, "q"), of(first, "", "q"));
  // `display: contents` has a style and no box.
  const std::string bare = "<p>A</p><p><u>B C</u></p>", pre = "#a{width:20px} #a::nth-fragment(2){white-space:pre} ";
  EXPECT_EQ(of(bare, pre + "u{display:contents}"), of(bare, pre));
  EXPECT_EQ(of(bare, pre), "0,0 20x10 A| 0,10 20x10 B C|");
  // The box's direction is that of its content.
  EXPECT_EQ(of("<p>A</p><p id=q>B</p>", "p{width:50px} #a::nth-fragment(2){direction:rtl}", "q"), of("<p>A</p><p id=q>B</p>", "p{width:50px} #a{direction:rtl}", "q"));
  // `::details-content` is between the element and what is in it.
  const std::string details = "<details open><summary>S</summary><p>A</p><p id=q>B</p></details>", half = "summary{list-style:none} p{line-height:1} details::details-content{font-size:5px} ";
  EXPECT_EQ(of(details, half + "#a::nth-fragment(2){color:red}", "q"), "0,15 100x5 B|");
  // Lines that were balanced in one font are so again in another.
  EXPECT_EQ(of("<p>aa aa aa aa</p>", "p{text-wrap:balance} #a::nth-fragment(2){font-size:20px;line-height:20px;height:20px}"), "0,0 100x10 aa aa| 0,10 100x20 aa aa|");
}

// A run-in goes into a block "that does not establish a new block formatting context" (CSS Display 3, 5), which a fragmentation container
// does: it stays an inline box before the first of the boxes, in a line of its own.
TEST(FragmentBoxes, ARunInStaysBeforeThem) {
  const Seen r("<div id=r>R</div><div id=a style='width:50px;height:10px'>A<br>B</div><p id=z></p>", "#r{display:run-in}");
  EXPECT_EQ(r.of("r"), "0,0 10x10 ");
  EXPECT_EQ(r.of("a"), "0,10 50x10 A| 0,20 50x10 B|");
  EXPECT_EQ(r.of("z"), "0,30 1280x0 ");
  // One in it goes into a block that is in it, as elsewhere.
  rows({{"width:50px;height:10px", "<div id=r>R</div><p>A</p><p>B</p>", "0,0 50x10 RA| 0,10 50x10 B|"}}, "#r{display:run-in}");
  rows({{"width:50px;height:10px", "<p>A</p><p>B</p>", "0,0 50x10 xA| 0,10 50x10 B|"}}, "#a::before{content:'x';display:run-in}");
}

// The boxes of a cell are siblings, so cells of its row, each in a column of the table's own; those of a caption are captions.
TEST(FragmentBoxes, CellsAndCaptions) {
  const std::string sheet = "table{border-spacing:0} td,caption{padding:0;text-align:left} b{display:block;break-before:region;font-weight:normal}";
  const auto table = [&](const std::string & in, const std::string & more = "") { return new Seen("<table id=t>" + in + "</table>", sheet + more); };
  std::unique_ptr<Seen> r(table("<tr><td id=a>AA<b>B</b><b>CCC</b><td id=n>N<tr><td id=m>M"));
  EXPECT_EQ(r->of("a"), "0,0 30x10 AA| 30,0 30x10 B| 60,0 30x10 CCC|") << "each as wide as all that is in them asks";
  EXPECT_EQ(r->of("n"), "90,0 10x10 N|") << "in the column after them";
  EXPECT_EQ(r->of("m"), "0,10 30x10 M|") << "the row after has a cell in the first";
  // Each spans what the cell does: "the fragment box ... is created as a next sibling of the previous one".
  r.reset(table("<tr><td id=a colspan=2>AA<b>B</b><td id=n>N<tr><td>1<td>2<td>3<td>4<td id=m>5"));
  EXPECT_EQ(r->of("a"), "0,0 20x10 AA| 20,0 20x10 B|");
  EXPECT_EQ(r->of("n"), "40,0 10x10 N|");
  EXPECT_EQ(r->of("m"), "40,10 10x10 5|");
  // `max-lines` ends a box, and a row is as high as its highest.
  r.reset(table("<tr><td id=a>A<br>B<br>C<td id=n>N", "#a{max-lines:2;vertical-align:top}"));
  EXPECT_EQ(r->of("a"), "0,0 10x20 A|B| 10,0 10x20 C|");
  // The height of a cell is only the least it has, so that nothing overflows it.
  r.reset(table("<tr><td id=a style='height:10px'>A<br>B"));
  EXPECT_EQ(r->of("a"), "0,0 10x20 A|B|");
  r.reset(table("<caption id=a style='height:10px'>A<br>B</caption><tr><td id=n>NNN"));
  EXPECT_EQ(r->of("a"), "0,0 30x10 A| 0,10 30x10 B|");
  EXPECT_EQ(r->of("n"), "0,20 30x10 NNN|");
}

// A rendered legend is "the first such child box" of its fieldset (HTML, 15.3.13), so the first of a legend's boxes is, and the others are
// boxes of the fieldset's content. A fieldset has its legend in its first box: it is no part of the content that the boxes divide.
TEST(FragmentBoxes, FieldsetsAndLegends) {
  const std::string sheet = "fieldset{margin:0;padding:0;border:2px solid;width:100px} legend{padding:0}";
  const Seen legend("<fieldset id=f><legend id=a style='height:10px'>AA<br>B</legend>C</fieldset>", sheet);
  EXPECT_EQ(legend.of("a"), "2,0 20x10 AA| 2,10 100x10 B|");
  EXPECT_EQ(legend.of("f"), "0,0 104x32 AA|B|C|");
  const Seen set("<fieldset id=a style='height:20px'><legend id=l>L</legend>A<br>B<br>C<br>D</fieldset>", sheet);
  EXPECT_EQ(set.of("l"), "2,0 10x10 L|");
  EXPECT_EQ(set.of("a"), "0,0 104x24 L|A| 0,24 104x24 B|C| 0,48 104x24 D|");
  const GLAY_Box * l = set.box("l");
  ASSERT_NE(l, nullptr);
  EXPECT_EQ(glay_box_first_child(glay_box_parent(l)), l) << "before the content, as in the document";
}

// An atomic run-in is a block container: each of its boxes goes where it goes.
TEST(FragmentBoxes, RunIns) {
  const std::string sheet = "#a{display:run-in flow-root;height:10px;vertical-align:top}";
  const Seen r("<div id=a>A<br>BB</div><p id=q>Q</p>", sheet);
  EXPECT_EQ(r.of("a"), "0,0 20x10 A| 20,0 20x10 BB|");
  EXPECT_EQ(r.of("q").substr(0, 11), "0,0 1280x10");
}

// An element with a `flow-into` is divided where it goes, and its `content` alone leaves one box that is empty.
TEST(FragmentBoxes, InANamedFlow) {
  const std::string sheet = "#r{flow-from:x;width:50px} #a{height:10px}";
  const Seen whole("<div id=a style='flow-into:x'>A<br>B<p id=q>C</p></div><div id=r></div>", sheet);
  EXPECT_EQ(whole.of("a"), "0,0 50x10 A| 0,10 50x10 B| 0,20 50x10 C|");
  EXPECT_EQ(whole.of("r"), "0,0 50x30 A|B|C|");
  const Seen content("<div id=a style='flow-into:x content'>A<br>B</div><div id=r></div>", sheet + "#a::nth-fragment(1){margin-left:7px}");
  EXPECT_EQ(content.of("a"), "7,0 1273x10 ");
  EXPECT_EQ(content.of("r"), "0,10 50x20 A|B|");
  // A region that is in its content is in the flow it goes into, which is laid out after the one that region shows.
  const Seen holds("<div id=a style='flow-into:x content'>A<div id=k></div></div><div id=r></div><div id=c>C</div>", sheet + "#c{flow-into:y} #k{flow-from:y}");
  EXPECT_EQ(holds.of("r"), "0,10 50x20 A|C|");
}

// A region with it has as many boxes as what is left of the flow needs, each a region of the chain. None after them has any of it, but where
// a box is the last for its style.
TEST(FragmentBoxes, ARegion) {
  const std::string body = "<div id=c>A<br>B<br>C<br>D</div><div id=r></div><div id=a>not shown</div><div id=s></div>";
  const std::string sheet = "#c{flow-into:x} #r,#a,#s{flow-from:x;height:10px;width:50px}";
  const Seen r(body, sheet);
  EXPECT_EQ(r.of("r"), "0,0 50x10 A|");
  EXPECT_EQ(r.of("a"), "0,10 50x10 B| 0,20 50x10 C| 0,30 50x10 D|");
  EXPECT_EQ(r.of("s"), "0,40 50x10 ");
  const Seen closed(body, sheet + "#a::nth-fragment(2){continue:normal}");
  EXPECT_EQ(closed.of("a"), "0,10 50x10 B| 0,20 50x10 C|");
  EXPECT_EQ(closed.of("s"), "0,30 50x10 D|");
  // With no box for the rest there is none for the regions after it either.
  const Seen none(body, sheet + "#a::nth-fragment(n+2){display:none}");
  EXPECT_EQ(none.of("a"), "0,10 50x10 B|");
  EXPECT_EQ(none.of("s"), "0,20 50x10 ");
  // What is in the flow inherits from its own parent, not from a box that shows it.
  const Seen style(body, sheet + "#a::nth-fragment(1){color:red;font-size:20px}");
  EXPECT_EQ(style.of("a"), "0,10 50x10 B| 0,20 50x10 C| 0,30 50x10 D|");
  // In what it names it is no region, and its boxes are of what is in it.
  const Seen cyclic("<div id=c>X<div id=a>A<br>B</div></div><div id=r></div>", "#c{flow-into:x} #a,#r{flow-from:x;width:50px} #a{height:10px}");
  EXPECT_EQ(cyclic.of("a"), "0,10 50x10 A| 0,20 50x10 B|");
}

// A ::before and an ::after with a box of their own are divided as an element is, and so is what is in a `details` below its summary.
TEST(FragmentBoxes, PseudoElements) {
  const std::string three = "{content:'A\\a B\\a C';white-space:pre;continue:fragments;width:50px;height:10px;display:";
  const auto before = [&](const std::string & more, const std::string & sheet = "") { return new Seen("<div id=p>D</div><p id=z></p>", "#p::before" + three + more + "}" + sheet); };
  std::unique_ptr<Seen> r(before("block"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,0 50x10 A| 0,10 50x10 B| 0,20 50x10 C|");
  EXPECT_EQ(r->of("p"), "0,0 1280x40 A|B|C|D|");
  r.reset(before("inline-block"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,0 50x10 A| 50,0 50x10 B| 100,0 50x10 C|");
  r.reset(before("block;float:left"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,0 50x10 A| 50,0 50x10 B| 100,0 50x10 C|");
  r.reset(before("block;position:absolute;top:5px"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,5 50x10 A| 0,5 50x10 B| 0,5 50x10 C|");
  r.reset(before("block;max-lines:2;height:auto"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,0 50x20 A|B| 0,20 50x10 C|");
  r.reset(before("block;height:30px;columns:2;column-gap:0;column-fill:auto"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,0 50x30 A|B|C|");
  // It is counted once, and has one marker.
  r.reset(before("list-item;list-style:decimal inside", "body{counter-reset:k} #p::before{counter-increment:k list-item} #z::before{content:counter(k)}"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,0 50x10 1. A| 0,10 50x10 B| 0,20 50x10 C|");
  EXPECT_EQ(r->of("z"), "0,40 1280x10 1|");
  // (The marker is first where the text is in the columns of the box, too.)
  const Seen columns("<div id=p></div>", "#p::before{content:'A\\a B';white-space:pre;display:list-item;list-style:decimal inside;columns:2;column-gap:0;width:100px}");
  EXPECT_EQ(columns.of("p", GLAY_PSEUDO_BEFORE), "0,0 100x10 1. A|B|");
  // Its first letter is not that of the element around it, as it is no part of that formatting context, and nothing after it is.
  r.reset(before("block;height:20px", "#p::first-letter{font-size:20px;line-height:20px}"));
  EXPECT_EQ(r->of("p", GLAY_PSEUDO_BEFORE), "0,0 50x20 A|B| 0,20 50x20 C|");
  EXPECT_EQ(r->of("p"), "0,0 1280x50 A|B|C|D|");
  // In an element that has boxes too, which are found with it.
  const Seen in("<div id=a style='width:100px;height:20px'>D</div>", "#a::after" + three + "block}");
  EXPECT_EQ(in.of("a"), "0,0 100x20 D|A| 0,20 100x20 B|C|");
  EXPECT_EQ(in.of("a", GLAY_PSEUDO_AFTER), "0,10 50x10 A| 0,20 50x10 B| 0,30 50x10 C|");
  // What is in a `details`, with the pseudo-elements that are in that, but not its summary.
  const std::string sheet = "summary{display:block} #d::details-content{continue:fragments;height:20px;width:100px}";
  const Seen d("<details id=d open><summary id=s>S</summary>A<br>B<p id=q>C</p></details>", sheet + "#d::details-content::before{content:'x';display:block}");
  EXPECT_EQ(d.of("s"), "0,0 1280x10 S|");
  EXPECT_EQ(d.of("d", GLAY_PSEUDO_DETAILS_CONTENT), "0,10 100x20 x|A| 0,30 100x20 B|C|");
  EXPECT_EQ(d.of("q"), "0,40 100x10 C|");
  const Seen closed("<details id=d><summary id=s>S</summary>A<br>B<br>C</details><p id=z></p>", sheet);
  EXPECT_EQ(closed.of("z"), "0,30 1280x0 ") << "what is skipped makes no box more";
  // What is in it may be divided itself.
  const Seen deep("<details id=d open><summary>S</summary><p id=q>A<br>B<br>C</p></details>", sheet + "#q{continue:fragments;height:10px;width:50px}");
  EXPECT_EQ(deep.of("d", GLAY_PSEUDO_DETAILS_CONTENT), "0,10 100x20 A|B| 0,30 100x20 C|");
  EXPECT_EQ(deep.of("q"), "0,10 50x10 A| 0,20 50x10 B| 0,30 50x10 C|");
  // The summary is not in that, so what has boxes in it has them where nothing below it is shown.
  const Seen inner("<details id=d><summary><p id=q>A<br>B<br>C</p></summary>D</details>", sheet + "#q{continue:fragments;height:20px;width:100px}");
  EXPECT_EQ(inner.of("q"), "0,0 100x20 A|B| 0,20 100x20 C|");
  const Seen both("<details id=d open><summary>S</summary>A</details>", sheet + "#d::details-content::after" + three + "block}");
  EXPECT_EQ(both.of("d", GLAY_PSEUDO_DETAILS_CONTENT), "0,10 100x20 A|A| 0,30 100x20 B|C|");
}

// A box whose `continue` is `collapse` is the last, and clamps what is left over for it as any line-clamp container does.
TEST(FragmentBoxes, TheLastClampsItsLines) {
  const std::string five = "A<br>B<br>C<br>D<br>E", blocks = "<p>A<br>B<br>C</p><p>D</p><p>E</p>";
  const auto row = [](const std::string & second, const std::string & inner, const std::string & want, const std::string & more = "") {
    rows({{"", inner, "0,0 100x20 A|B| 0,20 " + want}}, "#a{width:100px;height:20px} #a::nth-fragment(2){continue:collapse;" + second + "}" + more);
  };
  for (const std::string & inner : {five, blocks}) {
    row("max-lines:1", inner, "100x20 C|");
    row("max-lines:1;height:auto", inner, "100x10 C|");
    row("max-lines:2;height:auto", inner, "100x20 C|D|");
    // `auto`: as many as there is room for, of a height or a `max-height`.
    row("max-lines:auto", inner, "100x20 C|D|");
    row("max-lines:auto;height:15px", inner, "100x15 C|");
    row("max-lines:auto;height:auto", inner, "100x30 C|D|E|");
    row("max-lines:auto;height:auto;max-height:25px", inner, "100x20 C|D|");
    row("max-lines:auto;height:auto;max-height:15px;min-height:25px", inner, "100x25 C|D|");
    row("max-lines:1 auto;height:auto;max-height:25px", inner, "100x10 C|");
    row("max-lines:5 auto;height:auto;max-height:25px", inner, "100x20 C|D|");
    row("max-lines:auto;contain:size", inner, "100x20 C|D|E|"); // (all of them fit a height that is not theirs)
    row("max-lines:1;height:auto", inner, "100x10 C~|", "#a{block-ellipsis:ellipsis}");
  }
  // One that is there to be the only one is that container itself, and the last of others is none for a flex container.
  rows({{"", five, "0,0 100x20 A|B|"}}, "#a{width:100px} #a::nth-fragment(1){continue:collapse;max-lines:2}");
  rows({{"", "<p>" + five + "</p>", "0,0 100x20 A|B| 0,20 100x20 C|D|E|"}},
      "#a{width:100px;height:20px;display:flex} #a::nth-fragment(2){continue:collapse;max-lines:1}");
  // What is around it may divide it: it is still that box.
  const std::string columns = "<div style='columns:2;width:200px;column-gap:0;height:30px;column-fill:auto'><div id=a>" + five + "</div></div>";
  EXPECT_EQ(Seen(columns, "#a{height:20px} #a::nth-fragment(2){continue:collapse;max-lines:2;height:auto}").of("a"), "0,0 100x20 A|B| 0,20 100x10 C| 100,0 100x10 D|");
  // Its floats are clipped where its content box ends.
  EXPECT_EQ(Seen("<div id=a>" + five + "</div>", "#a{height:20px} #a::nth-fragment(2){continue:collapse;max-lines:1}").clipped(), "20;");
  EXPECT_EQ(Seen("<div id=a>" + five + "</div>", "#a{height:20px} #a::nth-fragment(2){continue:collapse;max-lines:2;height:auto}").clipped(), "20;");
  EXPECT_EQ(Seen("<div id=a>" + five + "</div>", "#a{height:20px} #a::nth-fragment(2){continue:collapse;max-lines:1;height:auto}").clipped(), "10;");
}

// What the boxes of a flex or a grid container divide is that container: its items are laid out as in one box as high as the first of them.
TEST(FragmentBoxes, FlexAndGridContainers) {
  const std::string sheet = "#a{display:flex;width:100px;height:20px}";
  const std::string three = "<p>A</p><p>B</p><p>C</p>";
  rows({
      {"", "<p>A<br>B<br>C</p>", "0,0 100x20 A|B| 0,20 100x20 C|"},
      {"", three, "0,0 100x20 A|B|C|"},
      {"flex-direction:column", three, "0,0 100x20 A|B| 0,20 100x20 C|"},
      {"flex-wrap:wrap;align-content:start", "<p style='width:60px'>A</p><p style='width:60px'>B</p><p style='width:60px'>C</p>", "0,0 100x20 A|B| 0,20 100x20 C|"},
      {"display:grid;grid-template-columns:50px 50px", three + three, "0,0 100x20 A|B|C|A| 0,20 100x20 B|C|"},
      {"display:-webkit-box;-webkit-box-orient:vertical", three, "0,0 100x20 A|B| 0,20 100x20 C|"},
      {"display:inline-flex;vertical-align:top", "<p>A<br>B<br>C</p>", "0,0 100x20 A|B| 100,0 100x20 C|"},
      // Text is in an item of its own, and `max-lines` is for block containers alone.
      {"flex-direction:column;height:10px", "A<p>B</p>C", "0,0 100x10 A| 0,10 100x10 B| 0,20 100x10 C|"},
      {"height:auto;max-lines:2", "<p>A<br>B<br>C</p>", "0,0 100x30 A|B|C|"},
      {"height:10px;display:-webkit-box;-webkit-box-orient:vertical", "A<span style='display:inline-block;width:10px'>B</span>", "0,0 100x10 A|B|"},
      {"flex-direction:column", "<p>A</p><p style='break-before:region'>B</p>", "0,0 100x20 A| 0,20 100x20 B|"},
  }, sheet);
  const auto item = [&](const std::string & style, const std::string & inner = "A", const std::string & more = "") {
    return Seen("<div id=a style='" + style + "'><p id=q>" + inner + "</p></div>", sheet + more).of("q");
  };
  EXPECT_EQ(item(""), "0,0 10x20 A|") << "it is stretched to the height of the box";
  EXPECT_EQ(item("align-items:center"), "0,5 10x10 A|");
  EXPECT_EQ(item("justify-content:end"), "90,0 10x20 A|");
  EXPECT_EQ(item("height:auto;min-height:40px"), "0,0 10x40 A|");
  EXPECT_EQ(item("height:auto;max-height:15px;align-items:end"), "0,0 10x10 A|");
  EXPECT_EQ(item("flex-direction:column;height:auto;max-height:15px", "", "#q{height:30px;min-height:0}"), "0,0 100x15 ") << "it shrinks";
  EXPECT_EQ(item("", "A", "#q{height:50%}"), "0,0 10x10 A|");
  EXPECT_EQ(item("display:grid;place-items:center"), "45,5 10x10 A|");
  EXPECT_EQ(item("display:grid;place-content:end"), "90,10 10x10 A|");
  // What is for a block container is not for its boxes.
  EXPECT_EQ(item("display:grid;columns:2;align-content:center"), "0,5 100x10 A|");
  EXPECT_EQ(item("flex-wrap:wrap;margin-trim:block", "A", "#q{margin-top:5px;align-self:start}"), "0,5 10x10 A|");
  // What is positioned in it is where it would be in one box.
  EXPECT_EQ(item("justify-content:end;align-items:end", "A", "#q{position:absolute}"), "90,10 10x10 A|");
  // The size of a box after the first is only where that begins and ends.
  EXPECT_EQ(Seen("<div id=a>" "<p id=q>A<br>B<br>C</p></div>", sheet + "#a::nth-fragment(1){height:10px}").of("a"), "0,0 100x10 A| 0,10 100x20 B|C|");
  EXPECT_EQ(Seen("<div id=a style='flex-direction:column'><p>A</p><p>B</p><p id=q>C</p></div>", sheet + "#a::nth-fragment(2){height:40px} #q{height:50%;flex-shrink:0}").of("q"),
      "0,20 100x10 C|");
  EXPECT_EQ(Seen("<div id=a style='height:auto'>A</div>", sheet + "#a::first-letter{font-size:20px;line-height:20px}").of("a"), "0,0 100x10 A|");
  // Its pseudo-elements are items, as is the text of one that is such a container itself.
  EXPECT_EQ(Seen("<div id=a style='flex-direction:column;height:10px'><p>A</p></div>", sheet + "#a::before{content:'x'} #a::after{content:'y'}").of("a"),
      "0,0 100x10 x| 0,10 100x10 A| 0,20 100x10 y|");
  EXPECT_EQ(Seen("<div id=p>D</div>", "#p::before{content:'A\\a B\\a C';white-space:pre;continue:fragments;width:50px;height:20px;display:flex;justify-content:end}")
                .of("p", GLAY_PSEUDO_BEFORE), "0,0 50x20 A|B| 0,20 50x20 C|");
  // An item of another whose height that container gives.
  const Seen in("<div style='display:flex;width:200px;height:40px'><div id=a style='display:flex;height:auto'><p id=q>A</p></div></div>", "#a{width:100px}");
  EXPECT_EQ(in.of("a"), "0,0 100x40 A|");
  EXPECT_EQ(in.of("q"), "0,0 10x40 A|");
  // That height is not taken for its own where the other is laid out anew.
  Seen beside("<div style='display:flex'><div style='width:25%'>AAAA BBBB</div><div id=a style='display:flex;height:auto'><p id=q>A</p></div></div>", "#a{width:20px}");
  for (const double width : {200, 400, 200}) {
    beside.layout(width);
    EXPECT_EQ(beside.of("q"), width > 200 ? "100,0 10x10 A|" : "50,0 10x20 A|") << width;
  }
  // The content of a fieldset is one, and its legend is not in that.
  const Seen set("<fieldset id=a style='display:flex;flex-direction:column;margin:0;padding:0;border:0'><legend id=l style='padding:0'>L</legend>" + three + "</fieldset>", "#a{width:100px;height:30px}");
  EXPECT_EQ(set.of("l"), "0,0 10x10 L|");
  EXPECT_EQ(set.of("a"), "0,0 100x30 L|A|B| 0,30 100x30 C|");
  EXPECT_EQ(Seen("<fieldset id=a style='display:-webkit-box;margin:0;padding:0;border:0'>" + three + "</fieldset>", sheet).of("a"), "0,0 100x20 A|B| 0,20 100x20 C|");
}

// A container that goes on in a box where its contents have other styles is laid out anew with those, and goes on at the same item.
TEST(FragmentBoxes, ContainersInBoxesOfOtherStyles) {
  const std::string sheet = "#a{width:100px;height:10px} #a::nth-fragment(2){line-height:5px} table{border-spacing:0} td{padding:0} .f{display:flex} .c{flex-direction:column} .g{display:grid}";
  const std::string four = "<p>A</p><p>B</p><p>C</p><p>D</p>", cells = "<tr><td>A<tr><td>B<tr><td>C<tr><td>D";
  const std::string want = "0,0 100x10 A| 0,10 100x10 B|C| 0,20 100x10 D|";
  const auto of = [&](const std::string & body, const std::string & more = "") { return Seen("<div id=a>" + body + "</div>", sheet + more).of("a"); };
  for (const std::string & body : std::vector<std::string>{"<div class=f><p>A<br>B<br>C<br>D</p></div>", "<div class='f c'>" + four + "</div>", "<div class=g>" + four + "</div>",
           "<div class=g><p>A<br>B<br>C<br>D</p></div>", "<table>" + cells + "</table>", "<table><tr><td>A<br>B<br>C<br>D</table>",
           "<table><tbody><tr><td><div class=f><div class=g>" + four + "</div></div></table>"}) {
    EXPECT_EQ(of(body), want) << body;
  }
  // Every other box has the first's styles again.
  EXPECT_EQ(of("<div class=g>" + four + "<p>E</p><p>F</p><p>G</p></div>", "#a::nth-fragment(4){line-height:5px}"),
      "0,0 100x10 A| 0,10 100x10 B|C| 0,20 100x10 D| 0,30 100x10 E|F| 0,40 100x10 G|");
  // Of a row that has begun the next box has what its item has left, and the row after it waits.
  const std::string tall = "<div class=g style='align-items:start'><p>A<br>B<br>C<br>D</p><p>E</p></div>";
  EXPECT_EQ(of(tall), "0,0 100x10 A| 0,10 100x10 B|C| 0,20 100x10 D| 0,30 100x10 E|");
  // The lines of a container keep the items that have begun, and those after them are laid out as they are now.
  const std::string wraps = "<div class=f style='flex-wrap:wrap'>" + four + "</div>", three = "#a{height:10px} .f p{width:30px} #a::nth-fragment(2){line-height:10px} ";
  EXPECT_EQ(of(wraps, three), "0,0 100x10 A|B|C| 0,10 100x10 D|");
  EXPECT_EQ(of(wraps, three + ".f p{width:50px} #a::nth-fragment(2) p{margin-left:10px}"), "0,0 100x10 A|B| 0,10 100x10 C| 0,20 100x10 D|");
  EXPECT_EQ(of("<div class=f style='flex-wrap:wrap'><p>A<br>B</p><p>C</p></div>", ".f p{width:50px} #a::nth-fragment(2) p{margin-left:10px}"), "0,0 100x10 A|C| 0,10 100x10 B|");
}

// Where a box begins is a place in the source, so that boxes or text before it may be others in the styles of the next one.
TEST(FragmentBoxes, OtherBoxesBeforeTheBreak) {
  const std::string sheet = "#a{width:30px;height:10px} ";
  const auto of = [&](const std::string & body, const std::string & more) { return Seen("<div id=a>" + body + "</div>", sheet + more).of("a"); };
  const std::string three = "0,0 30x10 a| 0,10 30x10 b| 0,20 30x10 c|";
  EXPECT_EQ(of("a b c d e f", "#a::nth-fragment(2){white-space:pre}"), "0,0 30x10 a b| 0,10 30x10 c d e f|");
  EXPECT_EQ(of("a b c d e f", "#a::nth-fragment(1){white-space:pre;font-size:5px}"), "0,0 30x10 a b c d e f|");
  EXPECT_EQ(of("a<br>b<br>c", "#a::nth-fragment(2){text-transform:uppercase;direction:rtl}"), three);
  // An inline box, or a block, that floats in one of them alone is over in both.
  const std::string inl = "<i>x</i>a<br>b<br>c", blocks = "<section>x</section><p>a</p><p>b</p><p>c</p>";
  EXPECT_EQ(of(inl, "#a::nth-fragment(2) i{float:left}"), "0,0 30x10 xa| 0,10 30x10 b| 0,20 30x10 c|");
  EXPECT_EQ(of(inl, "#a::nth-fragment(1) i{float:left}"), "0,0 30x10 x|a| 0,10 30x10 b| 0,20 30x10 c|");
  EXPECT_EQ(of(blocks, "#a::nth-fragment(2) section{float:left}"), "0,0 30x10 x| 0,10 30x10 a| 0,20 30x10 b| 0,30 30x10 c|");
  EXPECT_EQ(of(blocks, "#a::nth-fragment(1) section{float:left}"), "0,0 30x10 x|a| 0,10 30x10 b| 0,20 30x10 c|");
  // One that floats after the place does so there: the first box has no room for the line of its text.
  for (const char * const css : {"#a::nth-fragment(2) i{float:left}", "i{float:left}"}) {
    EXPECT_EQ(of("a<br><i>x</i>b<br>c", css), "0,0 30x10 a| 0,10 30x10 b|x| 0,20 30x10 c|") << css;
  }
  // Lines beside a block that floats in one of them, before and after it.
  EXPECT_EQ(of("<section>x</section>a<br>b<br>c", "#a::nth-fragment(2) section{float:left}"), "0,0 30x10 x| 0,10 30x10 a| 0,20 30x10 b| 0,30 30x10 c|");
  for (const char * const css : {"#a::nth-fragment(2) section{float:left}", "section{float:left}"}) {
    EXPECT_EQ(of("a<br>b<section>x</section>c", css), "0,0 30x10 a| 0,10 30x10 bc|x|") << css;
  }
  // White space between blocks that only `white-space: pre` has a line for is before the next block, and is nothing in the box after it.
  EXPECT_EQ(of("<p>a</p> <p>b</p> <p>c</p>", "#a::nth-fragment(2){white-space:pre}"), three);
  // One in the lines that are over is not placed again, two begin where the text goes on, and a first letter may be another text's.
  EXPECT_EQ(of("aa<i>x</i> bb cc", "#a::nth-fragment(2) i{float:left}"), "0,0 30x10 aax| 0,10 30x10 bb| 0,20 30x10 cc|");
  EXPECT_EQ(of("a<br><i>x</i><u>y</u>b<br>c", "#a::nth-fragment(2) :is(i,u){float:left}"), "0,0 30x10 a| 0,10 30x10 b|x|y| 0,20 30x10 c|");
  EXPECT_EQ(of("<i>x</i>aa bb cc", "#a::first-letter{color:red} #a::nth-fragment(2) i{float:left}"), of("<i>x</i>aa bb cc", ""));
  // The place in a text whose boxes are others, after an atomic inline and at one.
  EXPECT_EQ(of("<i>x</i>a <b>q</b> cc d", "b{display:inline-block} #a::nth-fragment(2) i{float:left} #a{width:40px}"), "0,0 40x10 xa |q| 0,10 40x10 cc d|");
  EXPECT_EQ(of("<i>x</i>aa <b>q</b> d", "b{display:inline-block} #a::nth-fragment(2) i{float:left}"), "0,0 30x10 xaa| 0,10 30x10  d|q|");
}

// `auto-fill` has as many columns as it had in the first box, whatever the width: else an item would come twice, or never.
TEST(FragmentBoxes, AutomaticColumnsStay) {
  const std::string four = "<p>A</p><p>B</p><p>C</p><p>D</p>", sheet = "#a{height:10px} .g{display:grid;grid-template-columns:repeat(auto-fill,50px)} ";
  const auto of = [&](const std::string & more) { return Seen("<div id=a><div class=g>" + four + "</div></div>", sheet + more).of("a"); };
  EXPECT_EQ(of("#a{width:50px} #a::nth-fragment(2){width:200px}"), "0,0 50x10 A| 0,10 200x10 B| 0,20 50x10 C| 0,30 50x10 D|");
  EXPECT_EQ(of("#a{width:100px} #a::nth-fragment(2){width:50px}"), "0,0 100x10 A|B| 0,10 50x10 C|D|");
  EXPECT_EQ(of("#a{width:100px} #a::nth-fragment(1){width:50px}"), "0,0 50x10 A| 0,10 100x10 B| 0,20 100x10 C| 0,30 100x10 D|");
  // And as many rows, where a ratio makes it higher.
  EXPECT_EQ(Seen("<div id=a><div class=g><p>A</p><p>B</p><p>C</p><p>D</p><p>E</p><p>F</p><p>G</p><p>H</p></div></div>",
                "#a{width:10px;height:10px} #a::nth-fragment(2){width:20px} .g{display:grid;aspect-ratio:1/4;grid-auto-flow:column;grid-template-rows:repeat(auto-fill,10px);grid-auto-columns:5px}").of("a"),
      "0,0 10x10 A|E| 0,10 20x10 B|F| 0,20 10x10 C|G| 0,30 10x10 D|H| 0,40 10x10 ") << "a quarter of its 80px is over with the second box, and so 10px of its 40px";
}

// "The size of the query container's principal box": of its fragment boxes, that of the first there is.
TEST(FragmentBoxes, AQueryContainer) {
  const std::string base = "#a{width:100px;height:20px;container-type:inline-size} #a::nth-fragment(n+2){width:40px} p{margin-left:10cqw}";
  const std::string body = "<div id=a><p id=q>A<br>B<br>C</p></div>", wide = "@container (min-width:60px){#q{line-height:20px}}";
  const auto q = [&](const std::string & css) { return Seen(body, base + css).of("q"); };
  EXPECT_EQ(q(""), "10,0 90x20 A|B| 10,20 30x10 C|");
  EXPECT_EQ(q(wide), "10,0 90x20 A| 10,20 30x20 B| 10,40 30x20 C|");
  EXPECT_EQ(q("#a::nth-fragment(1){display:none}" + wide), "4,0 36x20 A|B| 4,20 36x10 C|");
  EXPECT_EQ(q("#a{container-type:size}" + wide), "10,0 90x20 A| 10,20 30x20 B| 10,40 30x20 C|");
  // One in a box whose contents have other styles is one container still.
  EXPECT_EQ(Seen("<div id=a><section><p id=q>A</p><p>B</p><p>C</p></section></div>",
                "#a{width:100px;height:20px} #a::nth-fragment(2){color:red;width:50px} section{container-type:inline-size} p{margin-left:10cqw}").of("a"),
      "0,0 100x20 A|B| 0,20 50x20 C|");
}

// Each positioned box tries the options, and the element's record is the first's.
TEST(FragmentBoxes, PositionOptions) {
  const std::string sheet = "#w{position:relative;width:200px;height:100px} #a{position:absolute;left:0;top:90px;width:50px;height:20px;position-try-fallbacks:--x,--y}"
                            "@position-try --x{top:95px} @position-try --y{top:5px} #a::nth-fragment(2){top:40px}";
  const std::string body = "<div id=w><div id=a>A<br>B<br>C</div></div>";
  Seen r(body, sheet);
  const std::string want = "0,5 50x20 A|B| 0,40 50x20 C|";
  EXPECT_EQ(r.of("a"), want);
  for (int i = 0; i < 2; i++) {
    size_t n = 0;
    const GLAY_PositionChoice * c = glay_context_position_choices(r.cx.c, &n);
    ASSERT_EQ(n, 1u);
    EXPECT_EQ(c[0].option, 1u);
    ASSERT_EQ(gmark_cssom_document_set_position_option(r.p.doc, c[0].element, nullptr, 0, c[0].option, &c[0].containing_flow), GMARK_CSS_OK);
    r.p.sync();
    r.layout();
    EXPECT_EQ(r.of("a"), want) << i;
  }
  for (const double width : {900, 1280}) {
    r.layout(width);
    EXPECT_EQ(r.of("a"), want) << width << ": with nothing changed the record is the first's still";
  }
  // The later one too.
  EXPECT_EQ(Seen(body, sheet + "#a::nth-fragment(1){top:40px} #a::nth-fragment(2){top:90px}").of("a"), "0,40 50x20 A|B| 0,5 50x20 C|");
  // What is in it may say that it inherits what an option sets: then the option is not for it alone.
  const auto refused = [&](const std::string & css) {
    const Seen of("<div id=w><div id=a><p>A</p></div></div>", sheet + css, false);
    return of.cx.refused.features.empty() ? std::string() : of.cx.refused.features[0];
  };
  EXPECT_EQ(refused("p{margin-left:inherit}"), "");
  EXPECT_EQ(refused("p{position:relative;top:inherit}"), "a position option of a fragment box that its contents inherit from (7.Z1c)");
}

// "The root element": its boxes are siblings in the initial containing block. Their margins do not collapse (CSS 2, 8.3.1), and they have the
// principal writing mode.
TEST(FragmentBoxes, TheRoot) {
  const std::string on = "#a{continue:normal} html{continue:fragments}", three = "A<br>B<br>C";
  const struct {
    std::string sheet, body, want, area;
  } all[] = {
      {"html{height:20px}", three, "0,0 1280x20 A|B| 0,20 1280x20 C|", "0,0 1280x800"},
      {"", three, "0,0 1280x30 A|B|C|", "0,0 1280x800"},
      {"html{height:20px;margin:5px}", three, "5,5 1270x20 A|B| 5,35 1270x20 C|", "0,0 1280x800"},
      {"html{height:20px} html::nth-fragment(2){width:50px;margin-left:7px}", three, "0,0 1280x20 A|B| 7,20 50x20 C|", "0,0 1280x800"},
      {"html{height:50%}", three, "0,0 1280x400 A|B|C|", "0,0 1280x800"},
      {"html{height:50%}", "<p style='break-after:region'>A</p>B", "0,0 1280x400 A| 0,400 1280x400 B|", "0,0 1280x800"},
      {"html{height:700px;margin-bottom:9px}", "<p style='break-after:region'>A</p>B", "0,0 1280x700 A| 0,709 1280x700 B|", "0,0 1280x1418"},
      {"html{height:20px;width:1300px;margin-right:9px}", three, "0,0 1300x20 A|B| 0,20 1300x20 C|", "0,0 1309x800"},
      {"html{width:20px;writing-mode:vertical-rl}", three, "0,0 800x20 A|B| 0,20 800x20 C|", "0,0 800x1280"},
      {"html{width:20px} body{writing-mode:vertical-rl}", three, "0,0 800x20 A|B| 0,20 800x20 C|", "0,0 800x1280"},
      {"html{width:20px;float:left} body{writing-mode:vertical-rl}", three, "0,0 10x20 A|B| 10,0 10x20 C|", "0,0 800x1280"},
      {"html{height:20px;float:right}", three, "1270,0 10x20 A|B| 1260,0 10x20 C|", "0,0 1280x800"},
      {"html{height:20px;display:flex}", three, "0,0 1280x20 A|B| 0,20 1280x20 C|", "0,0 1280x800"},
      {"html{height:20px} body{height:10px;background:red}", three, "0,0 1280x20 A|B| 0,20 1280x20 C|", "0,0 1280x800"},
      // An absolutely positioned box in it is placed in the initial containing block, which is what contains it.
      {"html{height:20px} b{position:absolute;top:100px;left:7px}", "A<br>B<br>C<b>D</b>", "0,0 1280x20 A|B| 0,20 1280x20 C|", "0,0 1280x800"},
  };
  for (const auto & k : all) {
    const Seen r(k.body, on + k.sheet);
    EXPECT_EQ(r.root(), k.want) << k.sheet;
    EXPECT_EQ(r.area(), k.area) << k.sheet;
  }
  // One box is what the element's is without the property, in the principal writing mode too.
  for (const std::string css : {"", "html{display:flex}", "html{display:grid}", "html::before{content:'X'}", "html{overflow:scroll}", "html{overflow:hidden;width:2000px}"}) {
    for (const std::string more : {"", "body{writing-mode:vertical-rl}", "body{direction:rtl}"}) {
      const Seen r(three, on + css + more), plain(three, "#a{continue:normal}" + css + more);
      EXPECT_EQ(r.root(), plain.root()) << css << more;
      EXPECT_EQ(r.area(), plain.area()) << css << more;
    }
  }
  // In quirks mode it fills the viewport, and one that is divided is as high.
  EXPECT_EQ(Seen("<p style='break-after:region'>A</p>B", on, true, true).root(), "0,0 1280x800 A| 0,800 1280x800 B|");
  // As a fresh document is, at another width and after a change.
  const std::string body = "<div id=a>AAAA BBBB CCCC DDDD EEEE</div>", sheet = on + "html{height:20px}";
  Seen r(body, sheet);
  for (const double width : {60, 1280, 100, 45, 1280}) {
    r.layout(width);
    Seen fresh(body, sheet);
    fresh.layout(width);
    EXPECT_EQ(r.root(), fresh.root()) << width;
    EXPECT_EQ(r.area(), fresh.area()) << width;
  }
  GLAY_Change change = {r.p.el("html"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(gmark_tree_element_set_attribute(r.p.el("html"), nullptr, nullptr, "style", "height:10px", 11), GMARK_TREE_OK);
  r.p.sync();
  ASSERT_EQ(glay_context_changed(r.cx.c, &change, 1, nullptr), GLAY_OK);
  r.layout(100);
  EXPECT_EQ(r.root(), "0,0 100x10 AAAA BBBB| 0,10 100x10 CCCC DDDD| 0,20 100x10 EEEE|");
}

// The canvas is painted once, before every box of the root element, and all of them before what is in them.
TEST(FragmentBoxes, TheCanvas) {
  const auto painted = [](const std::string & body) {
    const Seen r(body, "#a{continue:normal} html{continue:fragments;height:20px;background:red;border-left:1px solid} p{position:relative;z-index:-1}");
    GLAY_PaintList * list = nullptr;
    GLAY_Error err{};
    EXPECT_EQ(glay_context_paint_list(r.cx.c, r.r, &list, &err), GLAY_OK) << (err.message ? err.message : "");
    std::string order;
    for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == GLAY_PAINT_CANVAS) {
        EXPECT_EQ(glay_box_node(it->box), r.p.el("html"));
        order += "canvas ";
      }
      else if (it->kind == GLAY_PAINT_DECORATIONS && it->box && glay_box_node(it->box) == r.p.el("html")) {
        order += "box ";
      }
      else if (it->kind == GLAY_PAINT_TEXT) {
        order += "text ";
      }
    }
    glay_paint_list_destroy(list);
    return order;
  };
  EXPECT_EQ(painted("A<br>B<br>C"), "canvas box box text text text text text ") << "a br is one of its own";
  EXPECT_EQ(painted("<p>A</p>B<br>C"), "canvas box box text text text text ") << "what has a negative `z-index` too";
  EXPECT_EQ(painted("<p>A</p>B<br>C<p style='margin-top:-20px;background:blue'>Z</p>"), "canvas box box text text text text text ") << "under no box of the root";
}

// The first box's styles of its own reach what is made after the walk: the twins of a first line's boxes, and the white space of an element with no box.
TEST(FragmentBoxes, TheFirstBoxsStylesAreThereAfterTheWalk) {
  const std::string sheet = "#a{width:100px;height:20px} b{display:inline-block;vertical-align:top} ";
  EXPECT_EQ(Seen("<div id=a><p><b id=q>x</b> y</p></div>", sheet + "p::first-line{color:red} #a::nth-fragment(1) b{font-size:20px;line-height:20px}").of("q"), "0,0 20x20 x|");
  // Two atomic inlines in an element with no box that does not wrap: there is no room for both, and no break between them.
  const std::string narrow = "#a{width:15px} b{width:10px} #a::nth-fragment(1) u{white-space:nowrap}";
  EXPECT_EQ(Seen("<div id=a><u style='display:contents'><b>x</b><b id=q>y</b></u></div>", sheet + narrow).of("q"), "10,0 10x10 y|");
}

// The box after the first has its own direction, and what is in it its own styles, where those are not the element's.
TEST(FragmentBoxes, ALaterBoxHasItsOwnDirectionAndInheritance) {
  const std::string body = "<div id=a><p>A<br>B</p><p id=q style='width:50%;margin:1px 0 0 10%'>C</p></div>", base = "#a{width:100px;height:20px} ";
  // (Offsets are logical: from the right in a box that is right to left, where the margin on the left is the one that gives way.)
  EXPECT_EQ(Seen(body, base + "#a::nth-fragment(2){direction:rtl}").of("q"), "0,20 50x10 C|");
  EXPECT_EQ(Seen(body, base + "#a::nth-fragment(1){direction:rtl}").of("q"), "10,20 50x10 C|");
  // A `details` in a later box: its content inherits from it, not from the box.
  const std::string sheet = "summary{list-style:none} details{font-size:12px} details::details-content{font-size:inherit;line-height:12px}"
                            "#a::nth-fragment(2){font-size:20px;line-height:20px}";
  EXPECT_EQ(Seen("<div id=a><section><details open><summary>S</summary><u style='display:contents'><p id=q>A</p></u></details></section></div>", base + sheet).of("q"), "0,20 100x12 A|");
}

// Lines and floats that go on in a box whose contents have other styles.
TEST(FragmentBoxes, LinesAndFloatsGoOnInOtherStyles) {
  const std::string sheet = "#a{width:100px;height:20px} p{text-wrap:balance} #a::nth-fragment(2){font-size:20px;line-height:20px}";
  // What was chosen for lines balanced in one font is not for the lines in another.
  EXPECT_EQ(Seen("<div id=a><p>aa aa aa aa aa aa aa</p></div>", sheet).of("a"), "0,0 100x20 aa aa aa|aa aa| 0,20 100x20 aa aa|");
  const std::string narrow = "#a{width:30px;height:10px} ";
  const auto of = [&](const std::string & body, const std::string & css) { return Seen("<div id=a>" + body + "</div>", narrow + css).of("a"); };
  // A float of the first box's styles alone is in the line again after it.
  EXPECT_EQ(of("<i>x</i>a<br>b<br><i>y</i>c<br>d", "#a::nth-fragment(1) i{float:left}"), "0,0 30x10 x|a| 0,10 30x10 b| 0,20 30x10 yc| 0,30 30x10 d|");
  // One that floats in the second box alone is counted there.
  EXPECT_EQ(of("a<i>x</i><br>b<br>c<i>y</i><br>d<br>e", "#a::nth-fragment(2) i{float:left}"), "0,0 30x10 ax| 0,10 30x10 b| 0,20 30x10 cy| 0,30 30x10 d| 0,40 30x10 e|");
  // Two floats at the break: the text goes on after both.
  EXPECT_EQ(of("ab<br><i>x</i><i>y</i>cd<br>ef", "#a::nth-fragment(2) i{float:left}"), "0,0 30x10 ab| 0,10 30x10 x|y| 0,20 30x10 cd| 0,30 30x10 ef|");
  // The place is in a text that the first box has in two pieces, at another byte of the piece that goes on.
  EXPECT_EQ(of("<p>ab cd ef gh</p>", "#a::nth-fragment(2) p::first-letter{float:left}"), "0,0 30x10 ab| 0,10 30x10 cd| 0,20 30x10 ef| 0,30 30x10 gh|");
}

// The root's boxes float as the element's one would, and are measured as a flex item's content is, with no height given to them yet.
TEST(FragmentBoxes, FloatedRootsAndImposedHeights) {
  EXPECT_EQ(Seen("A<br>B<br>C", "#a{continue:normal} html{continue:fragments;height:20px;float:left}").root(), "0,0 10x20 A|B| 10,0 10x20 C|");
  // CSS Flexbox 1, 4.5: the automatic minimum size of the item is its content's, which is higher than the container.
  EXPECT_EQ(Seen("<div style='display:flex;height:40px;flex-direction:column'><div id=a style='flex:1'>A<br>B<br>C<br>D<br>E<br>F<br>G</div></div>",
                "#a{width:100px;height:auto;continue:fragments;display:flex;flex-direction:column} #a::nth-fragment(2){continue:collapse;max-lines:auto}").of("a"),
      "0,0 100x70 A|B|C|D|E|F|G|");
}

// The viewport's scrollbars are as the root element says, whose boxes are in an anonymous box here.
TEST(FragmentBoxes, TheRootsScrollbars) {
  const struct {
    const char * css;
    double width;
  } all[] = {{"overflow:scroll", 785}, {"overflow:scroll;scrollbar-width:none", 800}, {"overflow:scroll;scrollbar-width:thin", 792}, {"scrollbar-gutter:stable", 785}};
  for (const auto & k : all) {
    Seen r("A<br>B<br>C", std::string("#a{continue:normal} html{continue:fragments;height:20px;") + k.css + "}", false);
    GLAY_Environment e = viewport(800);
    e.scrollbar_thickness = glay_unit_from_raw(15 * 64, nullptr);
    e.scrollbar_thin_thickness = glay_unit_from_raw(8 * 64, nullptr);
    glay_layout_result_unref(r.r);
    r.r = nullptr;
    ASSERT_EQ(glay_context_layout(r.cx.c, &e, &r.r, nullptr), GLAY_OK) << k.css;
    const std::string w = std::to_string(static_cast<int>(k.width)) + "x20 ";
    EXPECT_EQ(r.root(), "0,0 " + w + "A|B| 0,20 " + w + "C|") << k.css;
  }
}

TEST(FragmentBoxes, WhatIsRefused) {
  const auto refused = [&](const std::string & css, const std::string & body = "<div id=a>a<i>b</i></div>") {
    const Seen r(body, css, false);
    std::string all;
    for (const std::string & f : r.cx.refused.features) {
      all += f + ";";
    }
    return all;
  };
  EXPECT_EQ(refused("#a{display:grid;position:relative} #a > *{position:absolute}"),
      "a positioned child of a grid container whose fragment boxes contain it (7.Z1c);");
  EXPECT_EQ(refused(""), "");
  EXPECT_EQ(refused("#a::nth-fragment(1){background:red;margin:3px}"), "");
  // A box whose contents have other styles goes on with the same content, where that is known to be the same.
  const std::string high = "#a{height:10px;width:100px} #a::nth-fragment(2){color:red}", three = "a<br>b<br>c";
  const auto in = [&](const std::string & css, const std::string & body) { return refused(high + css, "<div id=a>" + body + "</div>"); };
  EXPECT_EQ(in("", three), "");
  const std::string other = "contents with other boxes, or lines of other text, in a fragment box than in the one before it (7.Z1c);";
  EXPECT_EQ(in("#a::nth-fragment(2){white-space:pre;text-transform:uppercase;direction:rtl}", three), "");
  EXPECT_EQ(in("#a::nth-fragment(2) i{float:left}", "<i>x</i>" + three), "");
  EXPECT_EQ(in("#a::nth-fragment(2) i{float:left}", "<i>" + three + "</i>"), other) << "the lines go on in what floats there";
  EXPECT_EQ(in("#a::nth-fragment(2) p{float:left}", "<p>" + three + "</p>"), other) << "and so does the block";
  EXPECT_EQ(in("#a::nth-fragment(2) h1{float:left}", "x<h1></h1>" + three), other) << "its lines are the container's there";
  EXPECT_EQ(in("#a::nth-fragment(2) i{float:left}", "<p>a</p><p><i>b</i></p>"), "") << "it is after what is taken";
  EXPECT_EQ(in("#a::nth-fragment(2){text-transform:uppercase}", "<p>a</p><p>b</p>"), "") << "a line that begins there";
  const std::string kept = "a positioned box that goes on in a fragment box whose contents have other styles (7.Z1c);";
  for (const char * display : {"flex", "grid", "table"}) {
    const std::string box = "<div style='display:" + std::string(display) + "'>";
    EXPECT_EQ(in("", box + three + "</div>"), "") << display;
    EXPECT_EQ(in("#a::nth-fragment(2) i{float:left}", box + "<p><i>x</i>a</p><p>b</p></div>"), "") << display;
    EXPECT_EQ(in("", "<p>a</p>" + box + "b</div>"), "") << display;
  }
  EXPECT_EQ(in("#a::nth-fragment(2) td{float:left}", "<table><tr><td>a<tr><td>b</table>"), other) << "it has no cells there";
  EXPECT_EQ(in("", "<div style='position:relative'><div style='position:absolute'>" + three + "</div></div>"), kept);
  const std::string flows = "a named flow, a region or fragment boxes in fragment boxes whose contents have other styles (7.Z1c);";
  EXPECT_EQ(in("p{continue:fragments}", "<p>a</p><p>b</p>"), flows);
  EXPECT_EQ(in("u{flow-into:x} #z{flow-from:x}", "<u>a</u><p>b</p><p>c</p></div><div id=z>"), flows);
  const std::string one = "position options or the top layer in fragment boxes whose contents have other styles (7.Z1c);";
  EXPECT_EQ(in("p{container-type:inline-size}", "<p>a</p><p>b</p>"), "");
  EXPECT_NE(refused("#a::nth-fragment(1){color:red} i{position:absolute;position-try-fallbacks:flip-block}").find(one), std::string::npos);
  EXPECT_EQ(refused("#a::nth-fragment(1){writing-mode:vertical-rl}"), "");
  const std::string scrolls = "continue: fragments on a scroll marker, a marker group or a scroll button (7.Z1c);";
  EXPECT_EQ(refused("html{continue:fragments;height:9px} #a{continue:normal}"), "");
  EXPECT_EQ(refused("html{continue:fragments} html::scroll-button(down){content:'x'} #a{continue:normal}"),
      "scroll buttons or a marker group of a root element with fragment boxes (7.Z1c);");
  EXPECT_EQ(refused("#a{continue:normal;overflow:scroll;height:9px} #a::scroll-button(down){content:'x';display:block;continue:fragments}"), scrolls);
  // An inline box and a table's rows have nothing to divide.
  EXPECT_EQ(refused("#a{display:inline}"), "");
  EXPECT_EQ(refused("#a{display:table-row}"), "");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
