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

// Lines broken across fragmentainers (CSS Fragmentation 3, 3.3 and 4.4; design.md section 16).

#include "fragments.h"

#include <ghoti.io/layout-inline/layout.h>

#include <random>

using namespace fragments;

namespace {

struct Line {
  size_t piece;
  int32_t top, high, start, wide; // in the flow's root
  std::string text, runs;         // its bytes; and its runs, with where they are
  bool phantom;
};

std::vector<Line> lines_of(const Broken & b) {
  std::vector<Line> out;
  struct At {
    const GLAY_Fragment * f;
    int32_t x, y;
  };
  for (size_t i = 0; i < b.pieces.size(); i++) {
    std::function<void(At)> walk = [&](At at) {
      GLAY_LineText t;
      if (glay_fragment_line_text(at.f, &t)) {
        const GLAY_LogicalSize size = glay_fragment_size(at.f);
        std::ostringstream runs;
        for (size_t k = 0; k < t.run_count; k++) {
          GLAY_TextRun r;
          if (glay_text_run(at.f, k, &r)) {
            runs << int(r.kind) << "@" << r.run->pos << "+" << r.run->advance << "#" << r.run->glyph_count << " ";
          }
        }
        out.push_back({i, at.y, glay_unit_to_raw(size.block_size), at.x, glay_unit_to_raw(size.inline_size),
            std::string(t.text + t.line->start, t.line->end - t.line->start), runs.str(), t.phantom});
        return;
      }
      for (size_t k = 0; k < glay_fragment_child_count(at.f); k++) {
        const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, k);
        walk({glay_fragment_child(at.f, k), at.x + glay_unit_to_raw(o.inline_offset), at.y + glay_unit_to_raw(o.block_offset)});
      }
    };
    walk({glay_layout_result_fragment(b.pieces[i]), 0, 0});
  }
  return out;
}

std::string trimmed(std::string s) {
  const std::string br = "\xE2\x80\xA9"; // what a `<br>` is in the text
  for (;;) {
    if (s.size() >= br.size() && s.compare(s.size() - br.size(), br.size(), br) == 0) {
      s.resize(s.size() - br.size());
    }
    else if (!s.empty() && (s.back() == ' ' || s.back() == '\n')) {
      s.pop_back();
    }
    else {
      break;
    }
  }
  return s;
}

// The lines of each fragmentainer: `AA BB,CC | DD`.
std::string text_of(const Broken & b) {
  std::string out;
  size_t piece = 0;
  bool first = true;
  for (const Line & l : lines_of(b)) {
    for (; piece < l.piece; piece++) {
      out += " | ";
      first = true;
    }
    out += (first ? "" : ",") + trimmed(l.text);
    first = false;
  }
  return out;
}

// How many lines there are in each: `4+2`.
std::string counts(const Broken & b) {
  std::vector<size_t> n(b.pieces.size());
  for (const Line & l : lines_of(b)) {
    n[l.piece]++;
  }
  std::string out;
  for (size_t k : n) {
    out += (out.empty() ? "" : "+") + std::to_string(k);
  }
  return out;
}

// `n` lines of a letter each, at 20px a line.
std::string letters(size_t n) {
  std::string out;
  for (size_t i = 0; i < n; i++) {
    out += (i ? "<br>" : "") + std::string(1, static_cast<char>('a' + i % 26));
  }
  return out;
}

const Broken laid(const Flow & f, const Rooms & in = Rooms()) {
  Broken b = lay(f, in);
  EXPECT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_TRUE(b.refused.empty()) << (b.refused.empty() ? "" : b.refused[0]);
  return b;
}

// Columns 100px high; `lead` px of a box that is not divided come first.
TEST(FragmentLines, OrphansAndWidows) {
  const struct {
    int lead, lines;
    const char * style, * want;
  } rows[] = {
      {0, 7, "orphans:1;widows:1", "5+2"},
      {0, 5, "orphans:1;widows:1", "5"},
      {0, 12, "orphans:1;widows:1", "5+5+2"},
      {0, 6, "orphans:1;widows:2", "4+2"},     // Chromium's, as the next
      {0, 6, "orphans:1;widows:4", "2+4"},
      {0, 6, "orphans:2;widows:5", "2+4"},     // both cannot be: as near as can be with `orphans` kept
      {0, 6, "", "4+2"},                       // 2 each to begin with
      {80, 6, "orphans:2;widows:1", "0+5+1"},  // moves whole
      {60, 6, "orphans:3;widows:1", "0+5+1"},
      {60, 6, "orphans:2;widows:1", "2+4"},
      {60, 3, "orphans:2;widows:2", "0+3"},    // "a paragraph of three lines is not broken": Chromium has 2+1
      {60, 3, "orphans:1;widows:2", "1+2"},
      {100, 3, "orphans:1;widows:1", "0+3"},
      {95, 3, "orphans:1;widows:1", "0+3"},
      {0, 11, "orphans:1;widows:3", "5+3+3"},
      {0, 5, "orphans:9;widows:9", "5"},
      {0, 6, "orphans:9;widows:9", "5+1"},
      {0, 6, "orphans:2147483647;widows:1", "5+1"},
      {0, 6, "orphans:1;widows:2147483647", "5+1"},  // `widows` lines have no room together
      {0, 14, "orphans:1;widows:6", "5+5+4"},
      {0, 10, "orphans:1;widows:5", "5+5"},
      {0, 11, "orphans:4;widows:3", "5+4+2"},  // `orphans` counts in the second fragment too
      {0, 11, "orphans:6;widows:2", "5+5+1"},
      {20, 5, "orphans:1;widows:9", "0+5"},    // fewer than `widows`: "all lines in the block must be kept together"
  };
  for (const auto & row : rows) {
    Flow f((row.lead ? "<div class=m style=\"height:" + std::to_string(row.lead) + "px\"></div>" : "") + "<div id=a style=\"" + row.style +
        "\">" + letters(row.lines) + "</div>");
    EXPECT_EQ(counts(laid(f)), row.want) << row.lead << " " << row.lines << " " << row.style;
  }
}

// The box is not kept where it is by its own size, which has room, where that would leave too few lines.
TEST(FragmentLines, ABoxWhoseSizeEndsHereMovesForOrphans) {
  Flow g("<div id=s class=m style=\"height:90px\"></div><div id=a style=\"height:10px;orphans:1;widows:1\">a<br>b</div><div id=z class=m "
         "style=\"height:10px\"></div>");
  const Broken c = laid(g);
  const char * nor = "s 0:0+90 | a 1:0+10 | z 1:10+10"; // nor does it hold a line that has no room
  EXPECT_EQ(shown(g, c, nor), nor);
  Flow f("<div id=s class=m style=\"height:80px\"></div><div id=c><div id=a style=\"height:10px;orphans:2\">a<br>b</div><div id=z class=m "
         "style=\"height:10px\"></div></div>");
  const Broken b = laid(f);
  const char * want = "s 0:0+80 | c 1:0+20 | a 1:0+10 | z 1:10+10";
  EXPECT_EQ(shown(f, b, want), want);
}

TEST(FragmentLines, TheRestIsLaidWhereItGoesOn) {
  Flow f("<div id=a style=\"border:5px solid;padding:5px 0;orphans:1;widows:1;text-indent:20px\">aa bb cc dd ee ff gg</div><div id=z class=m "
         "style=\"height:10px\"></div>", "#t{width:60px}");
  Rooms in = high_of(50 * 64);
  in.wide = 60 * 64;
  const Broken b = laid(f, in);
  EXPECT_EQ(text_of(b), "aa,bb | cc,dd | ee,ff | gg");
  const char * want = "a 0:0+50 1:0+50 2:0+50 3:0+30 | z 3:30+10";
  EXPECT_EQ(shown(f, b, want), want);
  const std::vector<Line> l = lines_of(b);
  EXPECT_EQ(l[0].top, 10 * 64); // under the border and padding of the first fragment only
  EXPECT_EQ(l[2].top, 0);
}

// A model of the choice, over lines whose heights are known.
std::string chosen(const std::vector<int32_t> & high, int32_t lead, int32_t room, size_t orphans, size_t widows) {
  std::string out;
  size_t at = 0;
  for (size_t piece = 0; at < high.size(); piece++) {
    int32_t left = piece ? room : room - lead;
    size_t fit = 0;
    const size_t n = high.size() - at;
    while (fit < n && high[at + fit] <= left) {
      left -= high[at + fit++];
    }
    size_t stay = 0;
    int32_t last = 0;
    for (size_t i = 0; i < std::min(n, widows); i++) {
      last += high[high.size() - 1 - i];
    }
    const size_t w = last <= room ? widows : 1;
    if (fit == n) {
      stay = n;
    }
    else {
      for (size_t k = 1; k <= fit; k++) {
        if (k >= orphans && n - k >= w) {
          stay = k;
        }
      }
      if (!stay && (piece || !lead)) {
        stay = std::max<size_t>(1, std::max(std::min(fit, n > w ? n - w : 0), std::min(orphans, fit)));
      }
    }
    out += (out.empty() ? "" : "+") + std::to_string(stay);
    at += stay;
  }
  return out;
}

struct Paragraph {
  std::string body, style;
};

Paragraph random_text(std::mt19937 & rng, bool limits) {
  auto one = [&](std::initializer_list<const char *> of) { return std::string(*(of.begin() + rng() % of.size())); };
  auto chance = [&](unsigned percent) { return rng() % 100 < percent; };
  Paragraph out;
  auto word = [&]() {
    std::string w;
    for (unsigned n = 1 + rng() % 6; n; n--) {
      w += static_cast<char>('a' + rng() % 26);
      if (chance(4)) {
        w += "\xC2\xAD";
      }
    }
    return chance(6) ? "\xD7\x90\xD7\x91\xD7\x92" : w;
  };
  std::function<void(int)> some = [&](int depth) {
    for (unsigned n = 1 + rng() % (depth ? 5 : 24); n; n--) {
      switch (rng() % 14) {
      case 0:
        out.body += "<br>";
        break;
      case 1:
        out.body += "<b style=\"display:inline-block;width:" + one({"5", "30", "70"}) + "px;height:" + one({"5", "25", "45"}) + "px\"></b>";
        break;
      case 2:
        out.body += "<span style=\"padding:0 " + one({"0", "3", "15"}) + "px\"></span>";
        break;
      case 3:
      case 4:
        if (depth < 3) {
          out.body += "<span style=\"" + one({"padding:0 7px", "border:2px solid", "font-size:30px", "vertical-align:super", "margin-left:-6px",
              "white-space:nowrap", "letter-spacing:2px"}) + "\">";
          some(depth + 1);
          out.body += "</span>";
          break;
        }
        [[fallthrough]];
      default:
        out.body += word();
      }
      if (chance(80)) {
        out.body += chance(8) ? "\n" : " ";
      }
    }
  };
  some(0);
  out.style = "width:" + one({"60", "100", "137", "220"}) + "px;";
  if (chance(40)) {
    out.style += "text-align:" + one({"center", "right", "justify", "justify"}) + ";";
  }
  if (chance(30)) {
    out.style += "text-indent:" + one({"15px", "-10px", "15px hanging", "15px each-line"}) + ";";
  }
  if (chance(20)) {
    out.style += "white-space:" + one({"pre-wrap", "pre-line", "break-spaces"}) + ";";
  }
  if (chance(25)) {
    out.style += "text-wrap-style:" + one({"balance", "pretty"}) + ";";
  }
  if (chance(20)) {
    out.style += one({"direction:rtl;", "line-height:1.7;", "overflow-wrap:anywhere;", "hyphenate-limit-lines:1;", "unicode-bidi:plaintext;"});
  }
  if (limits) {
    out.style += "orphans:" + std::to_string(1 + rng() % 4) + ";widows:" + std::to_string(1 + rng() % 4) + ";";
  }
  return out;
}

std::string said(const Line & l) {
  std::ostringstream o;
  o << "[" << l.text << "] " << l.start << "+" << l.wide << " " << l.high << " " << l.runs;
  return o.str();
}

// Self-check: in a fragmentainer with room for all of it the text is as it is in none, and the pieces of it, wherever it is
// broken, are the lines of the whole, as many in each as the model says.
TEST(FragmentLines, RandomTextIsTheSameInOneFragmentainerAndInPieces) {
  size_t broken = 0, moved = 0;
  Rooms none;
  none.kind = GLAY_FRAGMENTATION_NONE;
  for (unsigned seed = 0; seed < 400; seed++) {
    std::mt19937 rng(seed);
    const Paragraph p = random_text(rng, true);
    const bool first = rng() % 5 == 0;
    const int lead = rng() % 3 ? 0 : 1 + rng() % 90;
    const std::string body = (lead ? "<div class=m style=\"height:" + std::to_string(lead) + "px\"></div>" : "") + "<div id=a style=\"" + p.style +
        "\">" + p.body + "</div>";
    Counter c; // before the boxes, which keep what they were laid out with
    Flow f(body, first ? "#a::first-line{font-size:32px}" : "");
    const std::vector<Line> whole = lines_of(laid(f, none)), one = lines_of(laid(f, high_of(100000 * 64)));
    ASSERT_EQ(whole.size(), one.size()) << seed << " " << body;
    std::vector<int32_t> high;
    for (size_t i = 0; i < whole.size(); i++) {
      ASSERT_EQ(whole[i].top, one[i].top) << seed << " " << body;
      ASSERT_EQ(said(whole[i]), said(one[i])) << seed << " " << i << " " << body;
      if (!whole[i].phantom) {
        high.push_back((i + 1 < whole.size() ? whole[i + 1].top : whole[i].top + whole[i].high) - whole[i].top);
      }
    }
    std::mt19937 again(seed);
    (void)random_text(again, true);
    const size_t o = std::stoul(p.style.substr(p.style.find("orphans:") + 8)), w = std::stoul(p.style.substr(p.style.find("widows:") + 7));
    for (int room : {100, 61, 173, 30, 1}) {
      const Broken b = laid(f, high_of(room * 64));
      const std::vector<Line> parts = lines_of(b);
      ASSERT_EQ(parts.size(), whole.size()) << seed << " " << room << " " << body;
      {
        // With an allocator that is not the context's nothing is kept from one fragment to the next, and all is the same.
        Rooms in = high_of(room * 64);
        in.allocator = &c.a;
        in.wide = 101 * 64; // no width that is kept
        Rooms like = in;
        like.allocator = nullptr;
        const std::vector<Line> x = lines_of(laid(f, in)), y = lines_of(laid(f, like));
        ASSERT_EQ(x.size(), y.size());
        for (size_t i = 0; i < x.size(); i++) {
          ASSERT_EQ(said(x[i]) + std::to_string(x[i].top), said(y[i]) + std::to_string(y[i].top)) << seed << " " << room << " " << i << " " << body;
        }
      }
      for (size_t i = 0; i < parts.size(); i++) {
        ASSERT_EQ(said(parts[i]), said(whole[i])) << seed << " " << room << " line " << i << " " << body;
      }
      if (high.size() == whole.size() && lead <= room && !high.empty()) {
        const std::string want = chosen(high, lead * 64, room * 64, o, w);
        ASSERT_EQ(counts(b), want) << seed << " " << room << " o" << o << " w" << w << " " << body;
        broken += want.find('+') != std::string::npos;
        moved += want[0] == '0';
      }
    }
  }
  EXPECT_GT(broken, 500u);
  EXPECT_GT(moved, 20u);
}

// The lines `text-wrap: balance` chose with those before the break are followed at the same width, and chosen anew, from the
// first line that is left, at another.
TEST(FragmentLines, BalancedLinesAreChosenAnewAtAnotherWidth) {
  const std::string words = "aa bb cc dd ee ff gg hh ii jj kk";
  Flow f("<div id=a style=\"text-wrap:balance;orphans:1;widows:1\">" + words + "</div>", "#t{width:auto}");
  Rooms in = high_of(40 * 64);
  in.width = [](size_t i) { return (i ? 220 : 180) * 64; };
  const Broken b = laid(f, in);
  const std::string all = text_of(b);
  ASSERT_EQ(b.pieces.size(), 2u) << all;
  const std::string rest = all.substr(all.find('|') + 2);
  std::string left = rest;
  std::replace(left.begin(), left.end(), ',', ' ');
  Flow g("<div id=a style=\"text-wrap:balance\">" + left + "</div>", "#t{width:auto}");
  Rooms wide = high_of(1000 * 64);
  wide.wide = 220 * 64;
  EXPECT_EQ(rest, text_of(laid(g, wide))) << all;
}

// Nor is a percentage of the first fragment's width.
TEST(FragmentLines, WhatIsOfTheWidthIsOfEachFragments) {
  Flow f("<div id=a style=\"text-indent:10% hanging;orphans:1;widows:1\">a<br>b<br>c<br>d</div>", "#t{width:auto}");
  Rooms in = high_of(40 * 64);
  in.width = [](size_t i) { return (i ? 200 : 100) * 64; };
  const std::vector<Line> l = lines_of(laid(f, in));
  ASSERT_EQ(l.size(), 4u);
  const int px[] = {0, 10, 20, 20};
  for (size_t i = 0; i < 4; i++) {
    EXPECT_NE(l[i].runs.find("@" + std::to_string(px[i]) + "+"), std::string::npos) << l[i].runs;
  }
}

// A float that stays past the end of its fragmentainer is beside the lines in it: those counted for `widows` are the next one's.
TEST(FragmentLines, WidowsAreCountedInTheRoomOfTheNextFragment) {
  Flow f("<div id=a style=\"orphans:1;widows:2\"><b style=\"float:left;width:100px;height:130px;contain:size\"></b>aaaa bbbb cccc dddd eeee ffff gggg</div>",
      "#t{width:auto}");
  Rooms in = high_of(100 * 64);
  in.wide = 200 * 64;
  EXPECT_EQ(text_of(laid(f, in)), "aaaa,bbbb,cccc,dddd | eeee ffff,gggg");
}

// A token is of a text: after a change it goes on in the new one, or says that it cannot.
TEST(FragmentLines, WhatIsAfterTheBreakIsLaidFromTheTextAsItIs) {
  Flow f("<div id=a style=\"orphans:1;widows:1\">aaaa bbbb cccc dddd eeee ffff gggg</div>");
  const Broken b = laid(f);
  EXPECT_EQ(text_of(b), "aaaa,bbbb,cccc,dddd,eeee | ffff,gggg");
  // The first fragment again after the second: nothing is kept from one to the other that says otherwise.
  EXPECT_EQ(text_of(laid(f, high_of(40 * 64))), "aaaa,bbbb | cccc,dddd | eeee,ffff | gggg");
  EXPECT_EQ(text_of(laid(f)), "aaaa,bbbb,cccc,dddd,eeee | ffff,gggg");
}

// The box of `node` among those under `from`.
const GLAY_Box * box_of(const GLAY_Box * from, const void * node) {
  for (const GLAY_Box * b = glay_box_first_child(from); b; b = glay_box_next_sibling(b)) {
    if (glay_box_node(b) == node) {
      return b;
    }
  }
  return nullptr;
}

// A paragraph left half laid is kept for its next fragment. After a change its token is refused, wherever its box is now, and a layout from
// the start has nothing of what was kept.
TEST(FragmentLines, NothingIsKeptOverAChange) {
  Recycler memory;
  Flow f("<div id=a style=\"orphans:1;widows:1\">aaaa bbbb cccc dddd eeee ffff gggg</div><div id=b></div>",
      "#a.u{letter-spacing:5px} #b.v{height:10px}", "", &memory.a);
  GMARK_Tree_Node * a = f.p.el("#a"), * b = f.p.el("#b"), * text = gmark_tree_node_first_child(a);
  static const GLAY_Environment env = viewport();
  auto half = [&] {
    GLAY_Limits limits{};
    EXPECT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
    GLAY_ConstraintSpace s = space_of(100 * 64);
    GLAY_LayoutResult * r = nullptr;
    s.environment = &env;
    EXPECT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(100 * 64, nullptr), 0, 0, nullptr, &limits, nullptr), GLAY_OK);
    EXPECT_EQ(glay_layout(f.root, &s, &limits, nullptr, &r, nullptr), GLAY_OK);
    EXPECT_NE(glay_fragment_break_token(glay_layout_result_fragment(r)), nullptr);
    return r;
  };
  auto told = [&](GMARK_Tree_Node * node, auto kind) {
    f.p.sync();
    GLAY_Change ch{node, kind};
    ASSERT_EQ(glay_context_changed(f.cx.c, &ch, 1, nullptr), GLAY_OK);
  };
  auto changed = [&](GMARK_Tree_Node * node, auto kind) {
    told(node, kind);
    f.refresh();
  };
  // The next fragment of `box` from its token, or what is said of that.
  auto resumed = [&](const GLAY_Box * box, const GLAY_BreakToken * from) -> std::string {
    GLAY_Limits limits{};
    EXPECT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
    GLAY_ConstraintSpace s = space_of(100 * 64);
    s.environment = &env;
    Broken out;
    GLAY_LayoutResult * r = nullptr;
    EXPECT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(100 * 64, nullptr), 0, 1, from, &limits, nullptr), GLAY_OK);
    const GLAY_Result got = glay_resume(box, &s, from, &limits, nullptr, &r, nullptr);
    if (r) {
      out.pieces.push_back(r);
    }
    return got == GLAY_OK ? text_of(out) : got == GLAY_ERR_INVALID ? "refused" : "failed";
  };
  auto next = [&](GLAY_LayoutResult * before) {
    const std::string s = resumed(f.root, glay_fragment_break_token(glay_layout_result_fragment(before)));
    glay_layout_result_unref(before);
    return s;
  };
  EXPECT_EQ(next(half()), "ffff,gggg");

  // Another text, whose boxes are where the old ones were, with a character of two bytes across the byte of the token.
  GLAY_LayoutResult * old = half();
  const GLAY_Box * at = f.root;
  const std::string now = "aaaa bbbb cccc dddd eeee";
  const std::string wide = now + "\xC3\xA9" "hhh ii jj";
  ASSERT_EQ(gmark_tree_node_set_data(text, wide.data(), wide.size()), GMARK_TREE_OK);
  // Before the boxes are made again they read this text already.
  told(text, GLAY_CHANGE_TEXT);
  EXPECT_EQ(resumed(f.root, glay_fragment_break_token(glay_layout_result_fragment(old))), "refused");
  f.refresh();
  ASSERT_EQ(f.root, at);
  EXPECT_EQ(next(old), "refused");

  // The same with a text that could go on at that byte, and then with another style, which its boxes are made again for.
  old = half();
  const std::string like = now + " hhhh ii jj";
  ASSERT_EQ(gmark_tree_node_set_data(text, like.data(), like.size()), GMARK_TREE_OK);
  changed(text, GLAY_CHANGE_TEXT);
  ASSERT_EQ(f.root, at);
  EXPECT_EQ(next(old), "refused");
  EXPECT_EQ(text_of(laid(f)), "aaaa,bbbb,cccc,dddd,eeee | hhhh,ii jj");
  old = half();
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "u", 1), GMARK_TREE_OK);
  changed(a, GLAY_CHANGE_STYLE);
  ASSERT_EQ(f.root, at);
  EXPECT_EQ(next(old), "refused");
  EXPECT_EQ(text_of(laid(f)), "aaaa,bbbb,cccc,dddd,eeee | hhhh,ii,jj"); // 5 letters of 25px

  // A style whose boxes stay: what the changed box is in is another now, and the paragraph beside it is the one it was.
  old = half();
  ASSERT_EQ(gmark_tree_element_set_attribute(b, nullptr, nullptr, "class", "v", 1), GMARK_TREE_OK);
  changed(b, GLAY_CHANGE_STYLE);
  ASSERT_EQ(f.root, at);
  const GLAY_BreakToken * whole = glay_fragment_break_token(glay_layout_result_fragment(old));
  ASSERT_EQ(glay_break_token_child_count(whole), 1u);
  const GLAY_Box * para = box_of(f.root, a);
  ASSERT_NE(para, nullptr);
  EXPECT_EQ(resumed(para, glay_break_token_child(whole, 0)), "hhhh,ii,jj");
  GLAY_LayoutResult * again = half();
  EXPECT_FALSE(glay_break_token_equal(whole, glay_fragment_break_token(glay_layout_result_fragment(again))));
  EXPECT_EQ(next(again), "hhhh,ii,jj");
  EXPECT_EQ(next(old), "refused");
}

// Nor is it held for longer: after a change as much memory is in use as with no paragraph left half laid before it.
TEST(FragmentLines, WhatIsKeptGoesWithAChange) {
  auto held = [](bool lays) {
    static const GLAY_Environment env = viewport();
    Counter c;
    size_t live;
    {
      Flow f("<div id=a style=\"orphans:1;widows:1\">aaaa bbbb cccc dddd eeee ffff gggg</div>", "#a.u{letter-spacing:5px}", "", &c.a);
      GMARK_Tree_Node * a = f.p.el("#a");
      if (lays) {
        GLAY_Limits limits{};
        EXPECT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
        GLAY_ConstraintSpace s = space_of(100 * 64);
        GLAY_LayoutResult * r = nullptr;
        s.environment = &env;
        EXPECT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(100 * 64, nullptr), 0, 0, nullptr, &limits, nullptr), GLAY_OK);
        EXPECT_EQ(glay_layout(f.root, &s, &limits, &c.a, &r, nullptr), GLAY_OK);
        EXPECT_NE(glay_fragment_break_token(glay_layout_result_fragment(r)), nullptr);
        glay_layout_result_unref(r);
      }
      EXPECT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "u", 1), GMARK_TREE_OK);
      f.p.sync();
      GLAY_Change ch{a, GLAY_CHANGE_STYLE};
      EXPECT_EQ(glay_context_changed(f.cx.c, &ch, 1, nullptr), GLAY_OK);
      f.refresh();
      live = c.live;
    }
    EXPECT_EQ(c.live, 0u);
    return live;
  };
  EXPECT_EQ(held(true), held(false));
}

// What the box says of its break to who looks for a better one, and that it breaks where it is told to.
TEST(FragmentLines, WhatTheBreakIsWorthAndABreakAskedFor) {
  struct Said {
    std::string counts;
    GLAY_BreakAppeal appeal;
    size_t best;
    double tallest, shortage;
  };
  auto said_of = [&](const std::string & style, size_t lines, size_t stop) {
    Flow f("<div id=a style=\"" + style + "\">" + letters(lines) + "</div>");
    GLAY_BreakPoint * at = nullptr;
    const GLAY_Box * box = glay_box_first_child(f.root);
    if (stop) {
      EXPECT_EQ(glay_break_point_create(nullptr, box, GLAY_BREAK_AFTER_LINES, stop, GLAY_BREAK_APPEAL_PERFECT, nullptr, &at, nullptr), GLAY_OK);
    }
    // The lines' own box is what is asked for, as it says these of itself.
    static const GLAY_Environment env = viewport();
    GLAY_Limits limits{};
    EXPECT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
    GLAY_ConstraintSpace s = space_of(100 * 64);
    GLAY_Error e{};
    Broken b;
    GLAY_LayoutResult * r = nullptr;
    s.environment = &env;
    EXPECT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(100 * 64, nullptr), 0, 0, nullptr, &limits, &e), GLAY_OK);
    s.stop_at = at;
    EXPECT_EQ(glay_layout(box, &s, &limits, nullptr, &r, &e), GLAY_OK) << (e.message ? e.message : "");
    b.pieces.push_back(r);
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(r);
    Said out{counts(b), o->break_appeal, o->best_break ? glay_break_point_index(o->best_break) : 0, glay_unit_to_raw(o->tallest_unbreakable) / 64.0,
        o->has_shortage ? glay_unit_to_raw(o->shortage) / 64.0 : 0};
    glay_break_point_unref(at);
    return out;
  };
  const struct {
    const char * style;
    size_t lines, stop;
    Said want;
  } rows[] = {
      {"orphans:1;widows:1", 7, 0, {"5", GLAY_BREAK_APPEAL_PERFECT, 0, 20, 20}},
      {"orphans:1;widows:1", 3, 0, {"3", GLAY_BREAK_APPEAL_PERFECT, 2, 20, 0}}, // no break, and where one may be made
      {"orphans:3;widows:2", 7, 0, {"5", GLAY_BREAK_APPEAL_PERFECT, 0, 60, 20}},
      {"orphans:1;widows:3", 7, 0, {"4", GLAY_BREAK_APPEAL_PERFECT, 0, 60, 40}},  // all seven are what would change it
      {"orphans:4;widows:4", 6, 0, {"4", GLAY_BREAK_APPEAL_ORPHANS, 0, 120, 20}}, // none is right: the six are one piece
      {"orphans:1;widows:1", 7, 2, {"2", GLAY_BREAK_APPEAL_PERFECT, 0, 20, 0}},
      {"orphans:3;widows:1", 7, 2, {"2", GLAY_BREAK_APPEAL_ORPHANS, 5, 60, 0}},   // told to, where a better one is known
  };
  for (const auto & row : rows) {
    const Said got = said_of(row.style, row.lines, row.stop);
    EXPECT_EQ(got.counts, row.want.counts) << row.style << " " << row.lines << " " << row.stop;
    EXPECT_EQ(got.appeal, row.want.appeal) << row.style << " " << row.lines << " " << row.stop;
    EXPECT_EQ(got.best, row.want.best) << row.style << " " << row.lines << " " << row.stop;
    EXPECT_EQ(got.tallest, row.want.tallest) << row.style << " " << row.lines << " " << row.stop;
    if (!row.stop) {
      EXPECT_EQ(got.shortage, row.want.shortage) << row.style << " " << row.lines;
    }
  }
}

// `hyphenate-limit-last` reads the kind of break that ends the fragment.
TEST(FragmentLines, TheLastLineBeforeABreakMayNotEndInAHyphen) {
  auto of = [&](const char * limit, GLAY_FragmentationKind kind) {
    Flow f(std::string("<div id=a style=\"orphans:1;widows:1;hyphenate-limit-last:") + limit + "\">aa bb\xC2\xAD" "cc dd</div>", "#t{width:120px}");
    Rooms in = high_of(20 * 64);
    in.kind = kind;
    in.wide = 120 * 64;
    std::string out;
    for (const Line & l : lines_of(laid(f, in))) {
      out += (out.empty() ? "" : "|") + trimmed(l.text);
    }
    return out;
  };
  EXPECT_EQ(of("none", GLAY_FRAGMENTATION_COLUMN), of("page", GLAY_FRAGMENTATION_COLUMN));
  EXPECT_NE(of("column", GLAY_FRAGMENTATION_COLUMN), of("none", GLAY_FRAGMENTATION_COLUMN));
  EXPECT_NE(of("page", GLAY_FRAGMENTATION_PAGE), of("none", GLAY_FRAGMENTATION_PAGE));
  EXPECT_NE(of("column", GLAY_FRAGMENTATION_PAGE), of("none", GLAY_FRAGMENTATION_PAGE));
}

// What only one end of the box, or only its first lines, have: as `where high`, the first column being `high`.
TEST(FragmentLines, WhatBelongsToTheFirstOrTheLastLine) {
  const struct {
    const char * what, * style;
    int32_t high;
    size_t lines;
    const char * want;
  } rows[] = {
      // Lines of 30px, of which 5px at each end are trimmed: at the start of the box and not of its later fragments, and at its end
      // and not at a break ("whether trimming is applied per fragment or only to the start/end edges of its first/last fragments is
      // determined by 'box-decoration-break'", CSS Inline 3, "Trimming": `slice` here).
      {"trimmed at both ends", "line-height:30px;text-box:trim-both text", 100, 6, "a 0:0+100 1:0+85"},
      {"the trimmed end lets the last line in", "line-height:30px;text-box:trim-both text", 111, 4, "a 0:0+110"},
      {"no trimmed end at a break", "line-height:30px;text-box:trim-both text", 111, 5, "a 0:0+111 1:0+55"},
      // Lines of 20px in steps of 30px: each takes a whole step in each fragment.
      {"stepped lines", "line-height-step:30px", 100, 5, "a 0:0+100 1:0+60"},
      {"stepped lines that fit", "line-height-step:30px", 90, 3, "a 0:0+90"},
  };
  for (const auto & row : rows) {
    Flow f(std::string("<div id=a style=\"orphans:1;widows:1;") + row.style + "\">" + letters(row.lines) + "</div>");
    EXPECT_EQ(shown(f, lay(f, high_of(row.high * 64)), row.want), row.want) << row.what;
  }
}

// `text-align` by a character moves the lines of a cell, which is not broken: its table is laid whole, after a break as without one. Where
// a caller lays the cell itself in fragmentainers, one that fits is right, and one that breaks is refused.
TEST(FragmentLines, LinesAlignedByACharacter) {
  auto places = [](const Broken & b, size_t from, size_t n) {
    std::string out;
    const std::vector<Line> all = lines_of(b);
    for (size_t i = from; i < from + n && i < all.size(); i++) {
      out += trimmed(all[i].text) + " " + std::to_string(all[i].start) + " " + all[i].runs + "| ";
    }
    return out;
  };
  Rooms open = high_of(100 * 64);
  open.wide = 200 * 64;
  Rooms none = open;
  none.kind = GLAY_FRAGMENTATION_NONE;
  {
    const std::string table = "<table style=\"border-spacing:0;text-align:'X'\"><tr><td style=\"padding:0\">1X22<tr><td style=\"padding:0\">333X4</table>";
    Flow f("<div style=\"height:50px;break-after:column\"></div>" + table);
    const Broken b = laid(f, open), whole = laid(f, none);
    ASSERT_EQ(b.pieces.size(), 2u);
    const std::vector<Line> l = lines_of(b);
    ASSERT_EQ(l.size(), 2u);
    EXPECT_EQ(l[0].piece, 1u);
    EXPECT_NE(l[0].runs, l[1].runs); // "1" is two characters in from "333"
    EXPECT_EQ(places(b, 0, 2), places(whole, 0, 2));
  }
  open.axis = none.axis = 50 * 64;
  auto cell = [&](size_t lines) {
    std::string body;
    for (size_t i = 0; i < lines; i++) {
      body += std::string(i ? "<br>" : "") + (i % 2 ? "333X4" : "1X22");
    }
    return body;
  };
  const char * const style = "#t{display:table-cell;padding:0;text-align:'X'}";
  Flow fits(cell(3), style), breaks(cell(8), style);
  EXPECT_EQ(places(laid(fits, open), 0, 3), places(laid(fits, none), 0, 3));
  Rooms right = none;
  right.axis = -1;
  EXPECT_NE(places(laid(fits, none), 0, 3), places(laid(fits, right), 0, 3)); // (the axis moves them)
  // A cell that breaks has its lines where the whole one has them, also those laid again to end at the break.
  Rooms low = open;
  low.high = [](size_t) { return 70 * 64; };
  const Broken b = laid(breaks, low), whole = laid(breaks, none);
  EXPECT_GE(b.pieces.size(), 3u);
  const std::vector<Line> l = lines_of(b), w = lines_of(whole);
  ASSERT_EQ(l.size(), 8u);
  ASSERT_EQ(w.size(), 8u);
  for (size_t i = 0; i < 8; i++) {
    EXPECT_EQ(trimmed(l[i].text) + l[i].runs, trimmed(w[i].text) + w[i].runs) << i;
  }
}

// "Avoid breaks between lines alongside an initial letter" (CSS Inline 3, "Interaction with Fragmentation").
TEST(FragmentLines, LinesBesideAnInitialLetterStayTogether) {
  auto of = [&](const char * before, const char * want) {
    Flow f(std::string("<div id=s style=\"height:") + before + "\"></div><div id=a style=\"orphans:1;widows:1\">" + letters(8) + "</div>",
        "#a::first-letter{initial-letter:3}");
    return shown(f, lay(f, high_of(100 * 64)), want);
  };
  // The letter's own box, in `a` too, is 70px high in this font, so that four lines are beside it.
  const char * beside = "s 0:0+20 | a 0:20+80 0:20+70 1:0+80", * whole = "s 0:0+21 | a 1:0+100 1:0+70 2:0+60";
  EXPECT_EQ(of("20px", beside), beside);
  EXPECT_EQ(of("21px", whole), whole); // room for three: it goes whole
}

// The paragraph is made once for all of its fragments, and each lays its own lines.
TEST(FragmentLines, WorkGrowsWithTheLines) {
  auto work = [](const std::string & style, size_t lines, int32_t high) {
    std::string body;
    for (size_t i = 0; i < lines; i++) {
      body += "aaaa ";
    }
    Counter c;
    size_t n;
    {
      Flow f("<div id=a style=\"" + style + "\">" + body + "</div>", "", "", &c.a);
      Rooms in = high_of(high);
      in.allocator = &c.a;
      in.wide = 90 * 64;
      const size_t from = c.count;
      const Broken b = lay(f, in);
      EXPECT_EQ(b.result, GLAY_OK) << b.message;
      n = c.count - from;
    }
    EXPECT_EQ(c.live, 0u);
    return n;
  };
  for (const char * style : {"orphans:1;widows:1", "orphans:2;widows:2147483647", "text-wrap:balance", "text-wrap:pretty"}) {
    for (int32_t high : {100, 1}) {
      const size_t a = work(style, 100, high * 64), b = work(style, 200, high * 64), c = work(style, 400, high * 64);
      EXPECT_LT(c - b, (b - a) * 22 / 10) << style << " " << high;
    }
  }
  // Lines chosen together are chosen once, and not for each fragment.
  const size_t greedy = work("orphans:1;widows:1", 400, 100 * 64), even = work("orphans:1;widows:1;text-wrap:balance", 400, 100 * 64);
  EXPECT_LT(even, greedy * 21 / 20) << greedy;
}

TEST(FragmentLines, FailedAllocationsLeaveTheTokenUsable) {
  fail_each("<div id=a style=\"orphans:1;widows:1;text-wrap:pretty\">aaaa bbbb cccc dddd eeee ffff gggg</div>",
      [](const Flow &, const Broken & b) { return text_of(b); }, "aaaa,bbbb,cccc,dddd,eeee | ffff,gggg");
  fail_each("<div id=a style=\"orphans:1;widows:1\">a<br>b<br>c<br><b id=f style=\"float:left;width:10px;height:50px;contain:size\"></b>d<br>e<br>f</div>",
      [](const Flow & f, const Broken & b) { return text_of(b) + " " + shown(f, b, "f"); }, "a,b,c,d,e | f f 1:0+50");
}

struct Place {
  size_t piece;
  double top, high;
};

// Where the fragments of the box `id` are, in px.
std::vector<Place> places(const Flow & f, const Broken & b, const std::string & id) {
  std::vector<Place> out;
  const void * el = f.p.el(("#" + id).c_str());
  for (size_t i = 0; i < b.pieces.size(); i++) {
    std::function<void(const GLAY_Fragment *, int32_t)> walk = [&](const GLAY_Fragment * g, int32_t y) {
      if (el && glay_fragment_box(g) && glay_box_node(glay_fragment_box(g)) == el) {
        out.push_back({i, y / 64.0, glay_unit_to_raw(glay_fragment_size(g).block_size) / 64.0});
      }
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        walk(glay_fragment_child(g, k), y + glay_unit_to_raw(glay_fragment_child_offset(g, k).block_offset));
      }
    };
    walk(glay_layout_result_fragment(b.pieces[i]), 0);
  }
  return out;
}

// A float that a fragmentainer has no room for, and that is not divided, goes to the next one, the lines go on without it, and
// no float after it comes before it. Lines of 20px in columns of 100px; what they are in web pages is Chromium's.
TEST(FragmentLines, FloatsThatDoNotFitWaitForTheNextFragmentainer) {
  auto lines = [](const char * all) {
    std::string out;
    for (const char * c = all; *c; c++) {
      out += std::string(1, *c) + "<br>";
    }
    return out;
  };
  auto fl = [](const char * id, int high, const char * style = "float:left", int wide = 10) {
    return "<b id=" + std::string(id) + " style=\"" + style + ";width:" + std::to_string(wide) + "%;height:" + std::to_string(high) +
           "px;contain:size\"></b>";
  };
  auto lead = [](int high) { return "<div id=s class=m style=\"height:" + std::to_string(high) + "px\"></div>"; };
  const struct {
    std::string before, body;
    const char * style, * text, * want;
  } rows[] = {
      {"", lines("abc") + fl("f", 40) + "d<br>e<br>f", "", "a,b,c,d,e | f", "f 0:60+40"},
      {"", lines("abc") + fl("f", 60) + "d<br>e<br>f", "", "a,b,c,d,e | f", "f 1:0+60"},
      {"", lines("abc") + fl("f", 60) + "d", "", "a,b,c,d", "f 1:0+60"},
      {"", lines("abc") + fl("f", 60) + "d<br>e<br>f<br>g<br>h", "", "a,b,c,d,e | f,g,h", "f 1:0+60"},
      {"", lines("abc") + fl("f", 60, "float:left;margin-top:10px") + "d<br>e<br>f<br>g<br>h<br>i", "", "a,b,c,d,e | f,g,h,i", "f 1:10+60"},
      // (Its end margin needs room too.)
      {"", lines("abc") + fl("f", 40, "float:left;margin-bottom:10px") + "d<br>e<br>f<br>g", "", "a,b,c,d,e | f,g", "f 1:0+40"},
      {lead(80), fl("f", 60) + "a<br>b<br>c<br>d", "", "a | b,c,d", "s 0:0+80 | f 1:0+60"},
      // What clears it goes with it, and what clears the other side does not.
      {"", lines("abc") + fl("f", 60) + "d<br style=\"clear:left\">e<br>f<br>g", "", "a,b,c,d | e,f | g", "f 1:0+60"},
      {"", lines("abc") + fl("f", 60) + "d<br style=\"clear:right\">e<br>f<br>g", "", "a,b,c,d,e | f,g", "f 1:0+60"},
      // Those after it wait, on either side.
      {"", lines("abc") + fl("f", 60) + "d<br>" + fl("g", 10) + "e<br>f<br>g", "", "a,b,c,d,e | f,g", "f 1:0+60 | g 1:0+10"},
      {"", lines("abc") + fl("f", 60) + "d<br>" + fl("g", 10, "float:right") + "e<br>f<br>g", "", "a,b,c,d,e | f,g", "f 1:0+60 | g 1:0+10"},
      {"", lines("abc") + fl("f", 60) + fl("g", 20, "float:left;clear:left") + "d<br>e<br>f<br>g", "", "a,b,c,d,e | f,g", "f 1:0+60 | g 1:60+20"},
      // Below the floats that leave a line no room is a place to break.
      {"", fl("f", 100, "float:left", 100) + "a<br>b", "", " | a,b", "f 0:0+100"},
      {"", fl("f", 90, "float:left", 100) + "a<br>b", "", " | a,b", "f 0:0+90"},
      {lead(40), fl("f", 50, "float:left", 100) + "a<br>b", "", " | a,b", "s 0:0+40 | f 0:40+50"},
      {lead(80), fl("f", 50, "float:left", 100) + "a<br>b", "", "a | b", "s 0:0+80 | f 1:0+50"},
      {lead(20), fl("f", 40, "float:left", 100) + "a<br>b<br>c", "orphans:3", " | a,b,c", "s 0:0+20 | f 0:20+40"},
      {"", lines("abcd") + fl("f", 60, "float:left", 100) + fl("g", 60, "float:left", 100) + fl("h", 60, "float:left", 100) + "e<br>f<br>g", "",
          "a,b,c,d,e | f,g", "f 1:0+60 | g 2:0+60 | h 3:0+60"},
      {"", lines("abc") + fl("f", 60, "float:left", 100) + fl("g", 60, "float:left", 100) + "d<br style=\"clear:left\">e<br>f<br>g<br>h", "",
          "a,b,c,d |  | e,f | g,h", "f 1:0+60 | g 2:0+60"},
      // With no float before it the line has no gap above it, and the box moves whole.
      {lead(80), fl("f", 20) + "<i style=\"display:inline-block;width:10px;height:30px\"></i>a<br>b", "", " | \xEF\xBF\xBC" "a,b", "s 0:0+80 | f 1:0+20"},
      {lead(60), fl("f", 20) + "a<br>b<br>c", "orphans:3", " | a,b,c", "s 0:0+60 | f 1:0+20"},
      // At the very start it stays, whatever its height.
      {"", lines("a") + fl("f", 130) + lines("bcdefghi") + "j<br>k", "", "a,b,c,d,e | f,g,h,i,j | k", "f 1:0+130"},
      {"", lines("abcde") + fl("f", 20) + "f<br>g", "", "a,b,c,d,e | f,g", "f 1:0+20"},
      {"", lines("abcde") + fl("f", 20, "float:left;margin-bottom:-20px") + "f<br>g", "", "a,b,c,d,e | f,g", "f 1:0+20"},
  };
  for (const auto & row : rows) {
    Flow f(row.before + "<div id=a style=\"orphans:1;widows:1;" + row.style + "\">" + row.body + "</div>", "#t{width:200px}");
    const Broken b = lay(f, Rooms());
    ASSERT_EQ(b.result, GLAY_OK) << b.field << row.body;
    EXPECT_TRUE(b.refused.empty()) << row.body;
    EXPECT_EQ(text_of(b), row.text) << row.body;
    EXPECT_EQ(shown(f, b, row.want), row.want) << row.body;
  }
}

// A float in the text that the fragmentainer divides, or that a forced break is in, goes on beside the lines after it.
TEST(FragmentLines, AFloatThatBreaks) {
  const struct {
    const char * body, * text, * want;
  } rows[] = {
      {"<b id=f style=\"float:left;width:10px;height:60px\"></b>", "a,b,c,d,e | f", "f 0:60+40 1:0+20"},
      {"<b id=f style=\"float:left;width:10px;height:40px\"></b>", "a,b,c,d,e | f", "f 0:60+40"},
      {"<b id=f style=\"float:left;break-before:column;width:10px;height:40px\"></b>", "a,b,c,d,e | f", "f 0:60+40"},
      {"<b id=f style=\"float:left\"><i style=\"display:block;height:10px\"></i><i style=\"display:block;break-before:column;height:10px\"></i></b>",
          "a,b,c,d,e | f", "f 0:60+40 1:0+10"},
      {"<b id=f style=\"float:left;overflow:hidden;contain:size;width:10px;height:20px\"><i style=\"display:block\"></i><i "
       "style=\"display:block;break-before:column\"></i></b>", "a,b,c,d,e | f", "f 0:60+20"},
  };
  for (const auto & row : rows) {
    Flow f(std::string("<div id=a style=\"orphans:1;widows:1\">a<br>b<br>c<br>") + row.body + "d<br>e<br>f</div>", "#t{width:200px}");
    const Broken b = lay(f, Rooms());
    ASSERT_EQ(b.result, GLAY_OK) << b.message;
    EXPECT_TRUE(b.refused.empty()) << row.body;
    EXPECT_EQ(text_of(b), row.text) << row.body;
    EXPECT_EQ(shown(f, b, row.want), row.want) << row.body;
  }
}

// Lines beside floats are others in each fragment. What holds for all of them: with room for all it is as in none; the text is
// there once and in order; and each float begins no earlier than the one before it: a whole one is in one fragment, inside it or at its
// start, and one that may be divided is all there, in fragments that follow one another.
TEST(FragmentLines, RandomTextWithFloats) {
  size_t apart = 0, checked = 0, divided = 0;
  Rooms none;
  none.kind = GLAY_FRAGMENTATION_NONE;
  for (unsigned seed = 0; seed < 300; seed++) {
    std::mt19937 rng(seed);
    Paragraph p = random_text(rng, true);
    size_t n = 0;
    std::vector<int> highs; // of those that may be divided; -1: whole
    for (size_t at = 0; (at = p.body.find(' ', at)) != std::string::npos; at++) {
      if (p.body.rfind('<', at) != std::string::npos && p.body.find('>', p.body.rfind('<', at)) > at) {
        continue; // in a tag
      }
      if (rng() % 6 == 0) {
        const int high = int(rng() % 120);
        const bool parts = rng() % 2;
        highs.push_back(parts ? high : -1);
        const std::string b = "<b id=f" + std::to_string(n++) + " style=\"" + (parts ? "" : "contain:size;") + "float:" + (rng() % 2 ? "left" : "right") +
            ";width:" + std::to_string(rng() % 60) + "px;height:" + std::to_string(high) + "px;margin:" + std::to_string(rng() % 12) + "px 0 " +
            std::to_string(int(rng() % 12) - 4) + "px;clear:" + (rng() % 5 ? "none" : "both") + "\"></b>";
        p.body.insert(at, b);
        at += b.size();
      }
    }
    const std::string body = (rng() % 2 ? "" : "<div class=m style=\"height:" + std::to_string(1 + rng() % 90) + "px\"></div>") + "<div id=a style=\"" +
        p.style + "\">" + p.body + "</div>";
    Flow f(body);
    const std::vector<Line> whole = lines_of(laid(f, none)), one = lines_of(laid(f, high_of(100000 * 64)));
    ASSERT_EQ(whole.size(), one.size()) << seed << " " << body;
    std::string text;
    for (size_t i = 0; i < whole.size(); i++) {
      ASSERT_EQ(whole[i].top, one[i].top) << seed << " " << body;
      ASSERT_EQ(said(whole[i]), said(one[i])) << seed << " " << i << " " << body;
      text += whole[i].text;
    }
    for (int room : {100, 61, 173, 30, 1}) {
      const Broken b = lay(f, high_of(room * 64));
      ASSERT_EQ(b.result, GLAY_OK) << b.message << " " << seed << " " << room << " " << body;
      ASSERT_TRUE(b.refused.empty()) << b.refused[0] << " " << seed << " " << room << " " << body;
      checked++;
      std::string got;
      for (const Line & l : lines_of(b)) {
        got += l.text;
      }
      ASSERT_EQ(got, text) << seed << " " << room << " " << body;
      size_t last = 0;
      for (size_t i = 0; i < n; i++) {
        const std::vector<Place> at = places(f, b, "f" + std::to_string(i));
        ASSERT_FALSE(at.empty()) << i << " " << seed << " " << room << " " << body;
        ASSERT_GE(at[0].piece, last) << i << " " << seed << " " << room << " " << body;
        if (highs[i] >= 0) {
          double sum = 0;
          for (size_t k = 0; k < at.size(); k++) {
            sum += at[k].high;
            ASSERT_EQ(at[k].piece, at[0].piece + k) << i << " " << seed << " " << room << " " << body;
          }
          ASSERT_NEAR(sum, highs[i], 1e-6) << i << " " << seed << " " << room << " " << body;
          divided += at.size() > 1;
          apart += at[0].piece > last;
          last = at[0].piece;
          continue;
        }
        ASSERT_EQ(at.size(), 1u) << i << " " << seed << " " << room << " " << body;
        ASSERT_TRUE(at[0].top + at[0].high <= room + 4 || at[0].top <= 12) << i << " " << seed << " " << room << " " << body;
        apart += at[0].piece > last;
        last = at[0].piece;
      }
    }
  }
  EXPECT_GT(checked, 400u);
  EXPECT_GT(apart, 200u);
  EXPECT_GT(divided, 100u);
}

// The least block size of a fragmentainer is a CSS px, at any device pixel ratio.
TEST(FragmentLines, AFragmentainerIsAtLeastACssPxHigh) {
  GLAY_Limits limits{};
  ASSERT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
  for (const double ratio : {1.0, 1.5, 3.0, 0.5}) {
    const int32_t least = static_cast<int32_t>(64 * ratio);
    for (const int32_t asked : {0, 1, least - 1, least, least + 1, 100 * 64}) {
      GLAY_Environment env = viewport();
      GLAY_ConstraintSpace s = space_of(100 * 64);
      env.device_pixel_ratio = ratio;
      s.environment = &env;
      ASSERT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(asked, nullptr), 0, 0, nullptr, &limits, nullptr), GLAY_OK);
      EXPECT_EQ(glay_unit_to_raw(s.fragmentainer.block_size), std::max(asked, least)) << ratio << " " << asked;
    }
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
