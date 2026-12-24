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

// `continue: discard` (CSS Overflow 4; design.md section 17, "Discarded content"). No pinned browser has it: every length is worked by
// hand from the text. Text is set in Ahem at 10px, every glyph a 10px square and every line 10px high.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

const std::string kBase = "body{margin:0;font:10px/10px Ahem;orphans:1;widows:1} p{margin:0} #a{continue:discard}";

struct Seen {
  Page p;
  Context cx;
  GLAY_LayoutResult * r = nullptr;
  explicit Seen(const std::string & body, const std::string & sheet = "", bool strict = true) : p(body, kBase + sheet), cx(p, strict) {
    layout();
  }
  void layout() {
    GLAY_Environment e = viewport();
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
  // What is seen of `#id`, `x,y wxh` for each of its fragments but a flow's, and the text of the lines in it, `|` after each.
  std::string of(const std::string & id) const {
    std::string out;
    if (!r) {
      return "none";
    }
    walk(glay_layout_result_fragment(r), 0, 0, p.el(("#" + id).c_str()), false, out);
    return out;
  }

private:
  static std::string px(GLAY_Unit u) {
    return num(glay_unit_to_px(u));
  }
  static void walk(const GLAY_Fragment * f, double x, double y, const void * node, bool in, std::string & out) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      const GLAY_Box * b = glay_fragment_box(k);
      const GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      const double kx = x + glay_unit_to_px(o.inline_offset), ky = y + glay_unit_to_px(o.block_offset);
      if (glay_fragment_child_suppressed(f, i)) {
        continue;
      }
      const bool self = b && !glay_box_anonymous(b) && glay_box_node(b) == node;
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
      walk(k, kx, ky, node, in || self, out);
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
  const char * style, * inner, * want;
};

void rows(const std::vector<Row> & all, const std::string & sheet = "") {
  for (const Row & k : all) {
    const Seen r("<div id=a style='" + std::string(k.style) + "'>" + k.inner + "</div>", sheet, !std::strstr(k.inner, "position:absolute"));
    EXPECT_EQ(r.of("a"), k.want) << k.style << " " << k.inner;
  }
}

} // namespace

// "Content after the first region break is not rendered", and the break may be one that overflow makes. A column's worth of it is there.
TEST(Discard, WhatOverflowsIsNotThere) {
  rows({
      {"width:100px;height:20px", "A<br>B<br>C", "0,0 100x20 A|B|"},
      {"width:100px;height:25px", "A<br>B<br>C", "0,0 100x25 A|B|"},
      {"width:100px;height:30px", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;max-height:20px", "A<br>B<br>C", "0,0 100x20 A|B|"},
      {"width:100px;max-height:90px", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;min-height:20px", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;height:20px;padding:5px;border:1px solid", "A<br>B<br>C", "0,0 112x32 A|B|"},
      {"width:100px;height:20px", "<p>A</p><p>B</p><p>C</p>", "0,0 100x20 A|B|"},
      {"width:100px;height:20px", "<p>A</p><p style=\"height:10px\"></p><p>C</p>", "0,0 100x20 A|"},
      // `orphans`, `widows` and `break-inside` are as at any unforced break.
      {"width:100px;height:30px;widows:2", "A<br>B<br>C<br>D", "0,0 100x30 A|B|"},
      {"width:100px;height:30px", "<p>A</p><p style=\"break-inside:avoid\">B<br>C<br>D</p>", "0,0 100x30 A|"},
  });
}

// "A region break is forced after its Nth descendant in-flow line box", whatever `widows`, `orphans` and `break-inside` say.
TEST(Discard, MaxLinesForcesTheBreak) {
  rows({
      {"width:100px;max-lines:2", "A<br>B<br>C", "0,0 100x20 A|B|"},
      {"width:100px;max-lines:3", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;max-lines:4", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;max-lines:auto", "A<br>B<br>C", "0,0 100x30 A|B|C|"},
      {"width:100px;max-lines:1;orphans:2", "A<br>B<br>C", "0,0 100x10 A|"},
      {"width:100px;max-lines:2;widows:2", "A<br>B<br>C", "0,0 100x20 A|B|"},
      {"width:100px;max-lines:2", "<p>A</p><p style=\"break-inside:avoid\">B<br>C<br>D</p>", "0,0 100x20 A|B|"},
      {"width:100px;max-lines:2", "<p>A</p><p>B</p><p>C</p>", "0,0 100x20 A|B|"},
      {"width:100px;max-lines:2", "<div><p>A</p><p>B</p></div><div><p>C</p></div>", "0,0 100x20 A|B|"},
      {"width:100px;max-lines:2", "<p>A</p><p>B</p><p style=\"height:10px\"></p>", "0,0 100x20 A|B|"},
      {"width:100px;max-lines:2", "<p>A</p><p style=\"orphans:2;widows:2\">B<br>C<br>D</p>", "0,0 100x20 A|B|"},
      // The height ends it before.
      {"width:100px;max-lines:2;height:10px", "A<br>B<br>C", "0,0 100x10 A|"},
      {"width:100px;max-lines:2;max-height:10px", "A<br>B<br>C", "0,0 100x10 A|"},
      {"width:100px;max-lines:2;height:50px", "A<br>B<br>C", "0,0 100x50 A|B|"},
      {"width:100px;max-lines:2;max-height:50px", "A<br>B<br>C", "0,0 100x20 A|B|"},
      // The lines of an independent formatting context are not counted.
      {"width:100px;max-lines:2", "<p>A</p><div style=\"display:flow-root\">X<br>Y</div><p>B</p><p>C</p>", "0,0 100x40 A|X|Y|B|"},
      // Lines before a multi-column container's columns are none of the container's.
      {"width:100px;max-lines:2;columns:1;column-fill:auto;height:30px", "A<br>B<br>C<br>D", "0,0 100x30 A|B|C|"},
  });
}

// "or by another mechanism, such as the 'break-before'/'break-after' properties": of a region, or of whatever is nearest.
TEST(Discard, ForcedBreaksEndIt) {
  const char * const values[][2] = {{"region", "A|"}, {"always", "A|"}, {"all", "A|"}, {"column", "A|B|"}, {"page", "A|B|"}, {"avoid-region", "A|B|"}};
  for (const auto & v : values) {
    const std::string want = std::string(v[1]) == "A|" ? "0,0 100x10 A|" : "0,0 100x20 A|B|";
    const Seen before("<div id=a style='width:100px'><p>A</p><p style='break-before:" + std::string(v[0]) + "'>B</p></div>");
    EXPECT_EQ(before.of("a"), want) << v[0];
    const Seen after("<div id=a style='width:100px'><p style='break-after:" + std::string(v[0]) + "'>A</p><p>B</p></div>");
    EXPECT_EQ(after.of("a"), want) << v[0];
  }
  // At the end of all content there is none to break before.
  rows({{"width:100px;block-ellipsis:ellipsis", "<p>A</p><p style=\"break-after:region\">B</p>", "0,0 100x20 A|B|"}});
}

// A box that goes on after the break has no end edges, and its content box extends to the end of the fragmentainer (CSS Fragmentation 3,
// 5.1 and 5.4). A clamp point leaves them.
TEST(Discard, ABoxThatIsCutHasNoEnd) {
  const std::string inner = "<div id=b style='padding:3px;border:2px solid'>A<br>B<br>C</div>";
  EXPECT_EQ(Seen("<div id=a style='width:100px;max-lines:2'>" + inner + "</div>").of("b"), "0,0 100x25 A|B|");
  EXPECT_EQ(Seen("<div id=a style='width:100px;max-lines:2;height:60px'>" + inner + "</div>").of("b"), "0,0 100x60 A|B|");
  EXPECT_EQ(Seen("<div id=a style='width:100px;max-lines:2;box-decoration-break:clone'>" + inner + "</div>").of("a"), "0,0 100x25 A|B|");
  EXPECT_EQ(Seen("<div id=a style='width:100px;max-lines:2;continue:collapse'>" + inner + "</div>").of("b"), "0,0 100x30 A|B|");
  // One that ends with the last line is not cut, though a positioned box is after that in it.
  EXPECT_EQ(Seen("<div id=a style='width:100px;max-lines:1'><div id=b style='padding-bottom:4px'><p>A</p><p style='position:absolute'></p></div><p>C</p></div>", "", false)
                .of("b"),
      "0,0 100x14 A|");
}

// Why the flow goes on is told to who reads the token.
TEST(Discard, TheTokenSaysWhy) {
  const struct {
    const char * style;
    GLAY_BreakCause want;
  } cases[] = {{"max-lines:1", GLAY_BREAK_CAUSE_FORCED}, {"height:10px", GLAY_BREAK_CAUSE_ROOM}};
  for (const auto & k : cases) {
    const Seen r("<div id=a style='" + std::string(k.style) + "'>A<br>B</div>");
    const GLAY_Fragment * f = glay_layout_result_fragment(r.r);
    while (f && !glay_fragment_break_token(f)) {
      f = glay_fragment_child_count(f) ? glay_fragment_child(f, 0) : nullptr;
    }
    ASSERT_TRUE(f) << k.style;
    EXPECT_EQ(glay_break_token_cause(glay_fragment_break_token(f)), k.want) << k.style;
  }
}

// "This property affects a line box that immediately precedes a region break", forced or not, "ignoring any intervening absolutely positioned
// elements or element closing boundaries".
TEST(Discard, TheEllipsisIsOnTheLastLine) {
  rows({
      {"width:100px;max-lines:2;block-ellipsis:ellipsis", "A<br>B<br>C", "0,0 100x20 A|B~|"},
      {"width:100px;height:20px;block-ellipsis:ellipsis", "A<br>B<br>C", "0,0 100x20 A|B~|"},
      {"width:100px;max-height:20px;block-ellipsis:ellipsis", "A<br>B<br>C", "0,0 100x20 A|B~|"},
      {"width:100px;max-height:10px;max-lines:2;block-ellipsis:ellipsis", "A<br>B<br>C", "0,0 100x10 A~|"},
      {"width:100px;max-lines:2;block-ellipsis:ellipsis", "A<br>B", "0,0 100x20 A|B|"},
      {"width:100px;max-lines:2;block-ellipsis:\"XX\"", "A<br>B<br>C", "0,0 100x20 A|BXX|"},
      {"width:100px;max-lines:2;block-ellipsis:\"\"", "A<br>B<br>C", "0,0 100x20 A|B|"},
      // What it displaces is not there.
      {"width:50px;max-lines:2;block-ellipsis:ellipsis", "AAAA BB CC DD", "0,0 50x20 AAAA|BB~|"},
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p>A</p><div><p>B</p></div><p>C</p>", "0,0 100x20 A|B~|"},
      {"width:100px;max-lines:2;block-ellipsis:ellipsis", "<p>A</p><div><p>B</p></div><p>C</p>", "0,0 100x20 A|B~|"},
      {"width:100px;block-ellipsis:ellipsis", "<p>A</p><p style=\"break-before:region\">B</p>", "0,0 100x10 A~|"},
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p>A</p><p>B</p><p style=\"position:absolute\"></p><p>C</p>", "0,0 100x20 A|B~|"},
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<div style=\"position:relative\"><p>A</p><p>B</p><p style=\"position:absolute\"></p><p>C</p></div>",
          "0,0 100x20 A|B~|"},
      // A line box with nothing in it is "treated as not existing".
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p>A</p><p>B<br></p><p>C</p>", "0,0 100x20 A|B~|"},
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p>A</p><p>B</p><span></span><p>C</p>", "0,0 100x20 A|B~|"},
      // A block that has none is before the break, however high it is.
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p>A</p><p>B</p><p><span></span></p><p>C</p>", "0,0 100x20 A|B||"},
      // A block, or a line of another formatting context, is before the break.
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p>A</p><p style=\"height:10px\"></p><p>C</p>", "0,0 100x20 A|"},
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p>A</p><p style=\"display:flow-root\">B</p><p>C</p>", "0,0 100x20 A|B|"},
      // It is the line's block container's.
      {"width:100px;height:20px", "<p style=\"block-ellipsis:ellipsis\">A<br>B<br>C</p>", "0,0 100x20 A|B~|"},
      {"width:100px;height:20px;block-ellipsis:ellipsis", "<p style=\"block-ellipsis:no-ellipsis\">A<br>B<br>C</p>", "0,0 100x20 A|B|"},
  });
}

// What displaced content held may let no more in after it: "must not change which line box is the last one before the truncated content".
TEST(Discard, TheEllipsisDoesNotMoveTheBreak) {
  rows({
      {"width:40px;height:30px;block-ellipsis:\"XXX\"", "A <span style=\"font-size:20px;line-height:20px\">BB</span> C D EEEE", "0,0 40x30 A|XXX|"},
  });
}

// "similar to display: none": floats and positioned boxes after the break are not there; those before it are.
TEST(Discard, FloatsAndPositionedBoxesGoWithTheirPlace) {
  const std::string f = "<div id=f style='float:right;width:10px;height:10px'></div>", x = "<div id=x style='position:absolute;width:5px;height:5px'></div>";
  const std::string in = "<div id=a style='width:100px;position:relative;", more = "<p>C</p></div>";
  EXPECT_EQ(Seen(in + "max-lines:2'><p>A</p>" + f + x + "<p>B</p>" + more, "", false).of("f"), "90,10 10x10 ");
  EXPECT_EQ(Seen(in + "max-lines:2'><p>A</p>" + f + x + "<p>B</p>" + more).of("x"), "0,10 5x5 ");
  EXPECT_EQ(Seen(in + "max-lines:2'><p>A</p><p>B</p>" + f + x + more, "", false).of("f"), "");
  EXPECT_EQ(Seen(in + "max-lines:2'><p>A</p><p>B</p>" + f + x + more).of("x"), "");
  EXPECT_EQ(Seen(in + "max-lines:2;block-ellipsis:ellipsis'><p>A</p><p>B</p>" + f + x + more).of("x"), "");
  EXPECT_EQ(Seen(in + "max-lines:2'><p>A</p><p>B</p>" + x + "</div>").of("x"), "0,20 5x5 ");
  EXPECT_EQ(Seen(in + "max-lines:2'><div><p>A</p><p>B</p>" + x + "</div>" + more).of("x"), "");
  EXPECT_EQ(Seen(in + "height:20px'><p>A</p><p>B</p>" + x + more).of("x"), "0,20 5x5 ");
  EXPECT_EQ(Seen(in + "height:20px;block-ellipsis:ellipsis'><p>A</p><p>B</p>" + x + more).of("x"), "0,20 5x5 ");
  EXPECT_EQ(Seen(in + "max-lines:2'>A<br>B<br>C" + x + "</div>").of("x"), "");
  // A containing block that the break is in ends there, and what is placed by its end is above that.
  const std::string low = "<div id=x style='position:absolute;bottom:0;width:5px;height:5px'></div>";
  EXPECT_EQ(Seen(in + "max-lines:2'><div style='position:relative'>" + low + "<p>A</p><p>B</p><p>C</p></div></div>").of("x"), "0,15 5x5 ");
  EXPECT_EQ(Seen(in + "height:20px'><div style='position:relative'>" + low + "<p>A</p><p>B</p><p>C</p></div></div>").of("x"), "0,15 5x5 ");
  EXPECT_EQ(Seen(in + "max-lines:2'><div style='position:relative'>" + x + "<p>A</p><p>B</p><p>C</p></div></div>").of("x"), "0,0 5x5 ");
  EXPECT_EQ(Seen(in + "max-lines:1'><div><span style='position:relative'>A" + low + "<br>B</span></div></div>").of("x"), "0,5 5x5 ");
  // Such a box is no column container, so what is positioned makes it no higher.
  const std::string tall = "<div style='position:relative'><div style='position:absolute;width:5px;height:90px'></div><p>A</p><p>B</p>";
  EXPECT_EQ(Seen(in + "max-lines:2'>" + tall + "<p>C</p></div></div>").of("a"), "0,0 100x20 A|B|");
  EXPECT_EQ(Seen(in + "'>" + tall + "</div></div>").of("a"), "0,0 100x20 A|B|");
  // In more than one column, by the start of a box that the last of them knows to have ended.
  EXPECT_EQ(Seen(in + "columns:2;column-gap:0;column-fill:auto;continue:discard;height:20px'><div style='position:relative'><p>A</p><p>B</p><p>C</p>"
                     "<div id=x style='position:absolute;top:0;width:5px;height:5px'></div><p>D</p><p>E</p></div></div>").of("x"), "0,0 5x5 ");
  // And by its end, from a column that knows it.
  EXPECT_EQ(Seen(in + "columns:2;column-gap:0;column-fill:auto;height:20px'><div style='position:relative'>" + low + "<p>A</p><p>B</p><p>C</p><p>D</p><p>E</p></div></div>").of("x"), "50,15 5x5 ");
  EXPECT_EQ(Seen(in + "columns:2;column-gap:0;column-fill:auto;height:20px'><div style='position:relative'><div id=x style='position:absolute;bottom:22px;width:5px;height:5px'></div>"
                     "<p>A</p><p>B</p><p>C</p><p>D</p><p>E</p></div></div>").of("x"), "0,13 5x5 ");
  // The rows of a grid end with what is shown of it.
  const char * const areas[][3] = {{"grid-row:1/2;top:0", "0,0 5x5 ", "0,0 5x5 "}, {"grid-row:2/3;bottom:0", "0,15 5x5 ", "0,15 5x5 "}, {"grid-row:1/4;bottom:0", "0,15 5x5 ", "50,5 5x5 "},
      {"grid-row:1/6;bottom:0", "0,15 5x5 ", "50,15 5x5 "}, {"grid-row:3/4;top:2px", "0,22 5x5 ", "50,2 5x5 "}};
  for (const auto & k : areas) {
    const std::string grid = "<div style='position:relative;display:grid;grid-auto-rows:10px'><div id=x style='position:absolute;width:5px;height:5px;" + std::string(k[0]) + "'></div><p>A</p><p>B</p><p>C</p><p>D</p><p>E</p></div></div>";
    EXPECT_EQ(Seen(in + "height:20px'>" + grid).of("x"), k[1]) << k[0];
    EXPECT_EQ(Seen(in + "columns:2;column-gap:0;column-fill:auto;height:20px'>" + grid).of("x"), k[2]) << k[0] << " in columns";
  }
  // One that begins in a later column is there, and not past the end of the first.
  EXPECT_EQ(Seen(in + "columns:2;column-gap:0;column-fill:auto;continue:discard;height:20px'><div style='position:relative'>"
                     "<div id=x style='position:absolute;top:25px;width:5px;height:5px'></div><p>A</p><p>B</p><p>C</p><p>D</p><p>E</p></div></div>").of("x"), "50,5 5x5 ");
  // One that an anchor places does not wait for the content that is discarded.
  EXPECT_EQ(Seen(in + "height:20px'><div style='position:relative'><div id=x style='position:absolute;position-anchor:--a;top:anchor(bottom);width:5px;height:5px'></div>"
                     "<p style='anchor-name:--a'>A</p><p>B</p><p>C</p></div></div>").of("x"), "0,10 5x5 ");
  // Nothing divides one.
  EXPECT_EQ(Seen(in + "height:20px'><div style='position:relative'><div id=x style='position:absolute;top:15px;width:5px;height:30px'></div><p>A</p><p>B</p><p>C</p></div></div>").of("x"),
      "0,15 5x30 ");
}

// "This content is taken into account for the purpose of finding the box's min-content and max-content inline sizes"; its height is that of
// the content up to the first forced break.
TEST(Discard, IntrinsicSizesCountAll) {
  rows({
      {"float:left;max-lines:1", "A<br>BBBB", "0,0 40x10 A|"},
      {"width:min-content;max-lines:1", "A BBBB", "0,0 40x10 A|"},
      {"float:left;height:max-content;max-lines:1", "A<br>BBBB", "0,0 40x10 A|"},
  });
}

// The box begins a formatting context of its own, and its style is its content's: the first line's, and the trims of its ends.
TEST(Discard, TheBoxIsStillABlockContainer) {
  EXPECT_EQ(Seen("<div id=a style='width:100px;max-lines:1'><p style='margin:10px 0'>A</p><p>B</p></div><div id=z>Z</div>").of("z"), "0,20 1280x10 Z|");
  rows({
      {"width:100px;height:20px;margin-trim:block", "<p style=\"margin-top:10px\">A</p><p>B</p>", "0,0 100x20 A|B|"},
      {"width:100px;height:40px;align-content:end", "<p>A</p><p>B</p>", "0,0 100x40 A|B|"},
  });
  const std::string first = "#a::first-line{font-size:20px;line-height:20px}";
  rows({{"width:100px;max-lines:1", "A<br>B", "0,0 100x20 A|"}}, first);
  EXPECT_EQ(Seen("<div id=a style='width:100px;height:40px;align-content:end'><p id=p>A</p><p>B</p></div>").of("p"), "0,20 100x10 A|");
}

// It is a line-clamp container that clips its floats; one whose content is discarded has them divided, and the paint list has them unclipped.
TEST(Discard, FloatsArePainted) {
  for (const char * style : {"", "max-lines:2", "height:20px", "columns:2;column-fill:auto;height:20px"}) {
    Seen r("<div id=a style='width:100px;" + std::string(style) + "'><div id=f style='float:left;width:10px;height:40px;background:#080'></div>A<br>B<br>C</div>", "", false);
    GLAY_PaintList * list = nullptr;
    GLAY_Error err{};
    ASSERT_NE(r.r, nullptr) << style;
    EXPECT_EQ(glay_context_paint_list(r.cx.c, r.r, &list, &err), GLAY_OK) << style << ": " << (err.message ? err.message : "");
    glay_paint_list_destroy(list);
  }
}

// What is painted of `body`: each item's kind, step, text and rectangle.
std::string painted(const std::string & body, const std::string & sheet = "") {
  Seen r(body, sheet, false);
  GLAY_PaintList * list = nullptr;
  GLAY_Error err{};
  std::string out;
  if (!r.r) {
    return "no layout";
  }
  for (const auto & f : r.cx.refused.features) {
    out += "! " + f + "\n";
  }
  if (glay_context_paint_list(r.cx.c, r.r, &list, &err) != GLAY_OK) {
    return out + "no list: " + (err.message ? err.message : "");
  }
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    out += std::to_string(it->kind) + "/" + std::to_string(it->phase) + " " + std::to_string(it->node) + (it->box ? " p" + std::to_string(glay_box_pseudo(it->box)) : "");
    for (GLAY_Unit u : {it->rect.x, it->rect.y, it->rect.width, it->rect.height}) {
      out += " " + std::to_string(glay_unit_to_px(u));
    }
    out += "\n";
  }
  glay_paint_list_destroy(list);
  return out;
}

// Nothing of what comes after the first region break is painted: the list is that of the content before it alone.
TEST(Discard, WhatIsPaintedIsWhatIsBeforeTheBreak) {
  const std::string sheet = "ul,ol{margin:0;padding:0 0 0 20px}p,li,span,i{outline:1px solid;background:#eee}table{border-spacing:0}td,th{padding:0}"
                            "i{display:inline-block;width:10px;height:10px}.f{float:left;width:10px;height:10px;background:#080}";
  struct One {
    const char * style, * before, * after;
  };
  const One all[] = {
      {"max-lines:2", "<ul><li>A</li><li>B</li>", "<li>C</li><li>D</li></ul>"},
      {"max-lines:2", "<ol style='list-style-position:inside'><li>A</li><li>B</li>", "<li>C</li></ol>"},
      {"height:20px", "<ul><li>A</li><li>B</li>", "<li>C</li></ul><ul><li>D</li></ul>"},
      {"max-lines:2", "<p>A</p><p>B</p>", "<p>C</p><hr><p style='height:0;border-top:3px solid'></p>"},
      {"max-lines:1", "<p>A <i></i></p>", "<p><i></i></p><table><tr><td>B</table>"},
      {"max-lines:1", "<span>A<br></span>", "<span>B</span> <i></i><span>C</span>"},
      {"height:20px", "<table><tr><th>A<tr><td>B", "<tr><td>C<tr><td style='outline:1px solid;background:#eee'>D</table>"},
      {"max-lines:2", "A<br>B<br>", "<div style='display:flex'><p>C</p><p>D</p></div><div style='display:grid'><p>E</p></div>"},
      {"columns:3;column-fill:auto;height:20px;column-gap:10px;column-rule:2px solid", "A<br>B<br>C<br>D<br>E<br>F<br>", "G<br><p>H</p><p>I</p>"},
      {"columns:3;max-height:20px;column-gap:10px;column-rule:2px solid", "A<br>B<br>C<br>D<br>E<br>F<br>", "<p>G</p><ul><li>H</li></ul>"},
      {"columns:3;column-fill:auto;height:20px;column-rule:2px solid;column-gap:10px", "<ul><li>A</li><li>B</li><li>C</li></ul>", ""},
      {"max-lines:2", "A<b class=f></b><br>B<br>", "C<b class=f></b><br>D<div class=f></div>"},
      {"height:20px", "A<b class=f></b><br><div class=f></div>B<br>", "C<b class=f></b><br><div class=f></div>D"},
      {"columns:2;column-fill:auto;height:20px", "A<b class=f></b><br>B<br>C<br>D<b class=f></b><br>", "E<b class=f></b>"},
  };
  for (const One & k : all) {
    const std::string div = "<div id=a style='width:100px;continue:discard;" + std::string(k.style) + "'>";
    const std::string want = painted(div + k.before + "</div>", sheet);
    EXPECT_EQ(want.find_first_of("!n"), std::string::npos) << want; /* (nothing refused, and there is a list) */
    EXPECT_EQ(painted(div + k.before + k.after + "</div>", sheet), want) << k.style << " " << k.before << " || " << k.after;
  }
}

// What it scrolls holds its floats, which no clamp clips.
TEST(Discard, FloatsAreInWhatItScrolls) {
  for (const char * inner : {"<div class=f></div>A", "A<b class=f></b>"}) {
    std::string at[2];
    for (int i = 0; i < 2; i++) {
      Seen r("<div id=a style='width:100px;height:20px;padding:5px;overflow:auto;" + std::string(i ? "" : "continue:auto") + "'>" + inner + "</div>", ".f{float:left;width:150px;height:10px}", false);
      ASSERT_NE(r.r, nullptr);
      const GLAY_Fragment * f = glay_layout_result_fragment(r.r);
      const void * node = r.p.el("#a");
      while (f && !(glay_fragment_box(f) && glay_box_node(glay_fragment_box(f)) == node)) {
        f = glay_fragment_child_count(f) ? glay_fragment_child(f, glay_fragment_child_count(f) - 1) : nullptr;
      }
      ASSERT_NE(f, nullptr);
      GLAY_LogicalRect all;
      ASSERT_TRUE(glay_fragment_scrolling_area(f, &all));
      at[i] = std::to_string(glay_unit_to_px(all.size.inline_size)) + "x" + std::to_string(glay_unit_to_px(all.size.block_size));
    }
    EXPECT_EQ(at[0], at[1]) << inner;
  }
}

// `display: -webkit-box` with a vertical orientation is a block container where its content is discarded.
TEST(Discard, ALegacyVerticalBox) {
  rows({{"width:100px;display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;continue:discard", "A<br>B<br>C", "0,0 100x20 A|B~|"}});
}

// "any overflow columns are also not rendered".
TEST(Discard, OverflowColumns) {
  const std::string m = "width:90px;columns:3;column-gap:0;column-fill:auto;";
  const std::string lines = "A<br>B<br>C<br>D<br>E<br>F<br>G<br>H";
  EXPECT_EQ(Seen("<div id=a style='" + m + "height:20px'>" + lines + "</div>").of("a"), "0,0 90x20 A|B|C|D|E|F|");
  EXPECT_EQ(Seen("<div id=a style='" + m + "height:20px;max-lines:2;block-ellipsis:ellipsis'>" + lines + "</div>").of("a"), "0,0 90x20 A|B|C|D|E|F~|");
  const std::string p = "<p style='break-after:column'>";
  EXPECT_EQ(Seen("<div id=a style='" + m + "block-ellipsis:ellipsis'>" + p + "A</p>" + p + "B</p>" + p + "C</p><p>D<br>E</p></div>").of("a"), "0,0 90x10 A|B|C~|");
}

// In a region the ellipsis is that of the flow's lines, and after the last of them that is there.
TEST(Discard, ARegionHasItsEllipsis) {
  const std::string flow = "<div style='flow-into:x;block-ellipsis:ellipsis'>A<br>B<br>C<br>D<br>E<br>F<br>G<br>H</div><div id=a style='flow-from:x;";
  EXPECT_EQ(Seen(flow + "width:100px;height:20px'></div>").of("a"), "0,0 100x20 A|B~|");
  EXPECT_EQ(Seen(flow + "width:100px;max-lines:3'></div>").of("a"), "0,0 100x30 A|B|C~|");
  EXPECT_EQ(Seen(flow + "width:90px;columns:3;column-gap:0;column-fill:auto;height:20px'></div>").of("a"), "0,0 90x20 A|B|C|D|E|F~|");
}

// Columns that are balanced have room for all of it, unless they may not be so high or more breaks are forced than there are columns for.
TEST(Discard, BalancedColumns) {
  const std::string m = "<div id=a style='width:90px;columns:3;column-gap:0;block-ellipsis:ellipsis;", lines = "A<br>B<br>C<br>D<br>E<br>F<br>G<br>H";
  EXPECT_EQ(Seen(m + "'>" + lines + "</div>").of("a"), "0,0 90x30 A|B|C|D|E|F|G|H|");
  EXPECT_EQ(Seen(m + "max-height:20px'>" + lines + "</div>").of("a"), "0,0 90x20 A|B|C|D|E|F~|");
  const std::string p = "<p style='break-after:column'>";
  EXPECT_EQ(Seen(m + "'>" + p + "A</p><p>B<br>C<br>D<br>E</p></div>").of("a"), "0,0 90x20 A|B|C|D|E|");
  EXPECT_EQ(Seen(m + "max-height:10px'>" + p + "A</p><p>B<br>C<br>D<br>E</p></div>").of("a"), "0,0 90x10 A|B|C~|");
  EXPECT_EQ(Seen(m + "'>" + p + "A</p>" + p + "B</p>" + p + "C</p><p>D<br>E</p></div>").of("a"), "0,0 90x10 A|B|C~|");
}

// A change of the property, or of the text, is a layout from the start.
TEST(Discard, AChangeIsLaidOutAnew) {
  Seen r("<div id=a style='width:100px;max-lines:2;block-ellipsis:ellipsis'>A<br>B<br>C</div>");
  const std::string styles[][2] = {{"width:100px;continue:normal;max-lines:2", "0,0 100x30 A|B|C|"}, {"width:100px;max-lines:1", "0,0 100x10 A|"},
      {"width:100px;continue:collapse;max-lines:1", "0,0 100x10 A|"}, {"width:100px;max-lines:2;block-ellipsis:ellipsis", "0,0 100x20 A|B~|"}};
  for (const auto & s : styles) {
    GLAY_Change change = {r.p.el("#a"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(gmark_tree_element_set_attribute(r.p.el("#a"), nullptr, nullptr, "style", s[0].c_str(), s[0].size()), GMARK_TREE_OK);
    r.p.sync();
    ASSERT_EQ(glay_context_changed(r.cx.c, &change, 1, nullptr), GLAY_OK);
    r.layout();
    EXPECT_EQ(r.of("a"), s[1]) << s[0];
  }
}

// "Breaks applying to other fragmentation contexts (such as pagination of this box itself) do not cause any content to be discarded."
TEST(Discard, AColumnDividesTheBoxAndDiscardsNothing) {
  const std::string eight = "A<br>B<br>C<br>D<br>E<br>F<br>G<br>H", four = "A<br>B<br>C<br>D";
  const struct {
    int high;
    std::string style, inner, want;
  } rows[] = {
      {20, "", four, "0,0 50x20 A|B| 50,0 50x20 C|D|"},
      // Its own end, which another fragment of it may have.
      {20, "height:30px", four, "0,0 50x20 A|B| 50,0 50x10 C|"},
      {20, "height:20px", four, "0,0 50x20 A|B|"},
      {20, "max-height:30px;block-ellipsis:ellipsis", four, "0,0 50x20 A|B| 50,0 50x10 C~|"},
      // The lines are counted through all fragments.
      {20, "max-lines:3", four, "0,0 50x20 A|B| 50,0 50x10 C|"},
      {20, "max-lines:3;block-ellipsis:ellipsis", four, "0,0 50x20 A|B| 50,0 50x10 C~|"},
      {20, "max-lines:2", four, "0,0 50x20 A|B|"},
      {20, "max-lines:1", four, "0,0 50x10 A|"},
      // A forced break is of the context that its value names.
      {40, "", "<p>A</p><p style='break-before:column'>B</p>", "0,0 50x40 A| 50,0 50x10 B|"},
      {40, "", "<p>A</p><p style='break-before:region'>B</p>", "0,0 50x10 A|"},
      // Columns past the used count are not there, and those of the next row are.
      {20, "columns:2;column-gap:0;column-fill:auto", eight, "0,0 50x20 A|B|C|D| 50,0 50x20 E|F|G|H|"},
      {20, "columns:2;column-gap:0;column-fill:auto;height:30px", eight, "0,0 50x20 A|B|C|D| 50,0 50x10 E|F|"},
      {20, "columns:2;column-gap:0", "<p style='break-after:column'>A</p><p style='break-after:column'>B</p><p>C</p>", "0,0 50x10 A|B|"},
  };
  for (const auto & k : rows) {
    const std::string body = "<div style='columns:2;column-gap:0;width:100px;column-fill:auto;height:" + std::to_string(k.high) + "px'><div id=a style='" + k.style + "'>" +
        k.inner + "</div></div>";
    EXPECT_EQ(Seen(body).of("a"), k.want) << k.high << " " << k.style << " " << k.inner;
  }
  // What is positioned in it is where it is without them, there and not there.
  const std::string x = "<div id=x style='position:absolute;width:5px;height:5px;", end = "'></div>", in = "<div id=a style='width:50px;position:relative;", held = "<div style='position:relative'>";
  for (const std::string & doc : {in + "max-lines:2'><p>A</p>" + x + end + "<p>B</p><p>C</p></div>", in + "max-lines:2'><p>A</p><p>B</p>" + x + end + "<p>C</p></div>",
           in + "max-lines:2'>" + held + x + "bottom:0" + end + "<p>A</p><p>B</p><p>C</p></div></div>", in + "max-lines:2'>" + held + x + "top:25px" + end + "<p>A</p><p>B</p><p>C</p></div></div>",
           in + "max-lines:2'>" + held + x + "top:15px" + end + "<p>A</p><p>B</p><p>C</p></div></div>", in + "max-lines:2'>" + x + "bottom:0" + end + "<p>A</p><p>B</p><p>C</p></div>",
           in + "max-lines:2'>" + x + "top:25px" + end + "<p>A</p><p>B</p><p>C</p></div>"}) {
    EXPECT_EQ(Seen("<div style='columns:2;column-gap:0;width:100px;column-fill:auto;height:200px'>" + doc + "</div>", "", false).of("x"), Seen(doc, "", false).of("x")) << doc;
  }
  // Where the box ends is known in its last fragment.
  EXPECT_EQ(Seen("<div style='columns:2;column-gap:0;width:100px;column-fill:auto;height:20px'><div id=a style='position:relative;max-lines:3'>"
                 "<i id=x style='position:absolute;bottom:0;width:10px;height:10px'></i>" + four + "</div></div>").of("x"), "50,0 10x10 ");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
