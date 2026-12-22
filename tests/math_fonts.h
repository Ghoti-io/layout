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

// Fonts for the tests of src/math/: files read by path, and small fonts written here byte by byte, whose every number is
// the test's, for what no published font does (a constant for each entry, an assembly of thousands of parts, a table cut
// short). A made font's glyphs are rectangles, TrueType outlines, 1,000 units to the em. Glyph 0 is `.notdef`.

#ifndef GHOTI_IO_GLAY_TESTS_MATH_FONTS_H
#define GHOTI_IO_GLAY_TESTS_MATH_FONTS_H

#include <gtest/gtest.h>

#include <ghoti.io/font/blob.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/font/math.h>
#include <ghoti.io/layout/allocator.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace math_fonts {

struct Face {
  std::vector<uint8_t> bytes; // a made font's, which the blob reads
  GFNT_Blob * blob = nullptr;
  GFNT_Face * face = nullptr;
  explicit Face(const std::string & path) {
    if (gfnt_blob_create_file(path.c_str(), nullptr, nullptr, &blob, nullptr) != GFNT_OK || !load()) {
      const bool math = path.find("fonts/math/") != std::string::npos && path.find("..") == std::string::npos;
      ADD_FAILURE() << path << " cannot be loaded: run tools/" << (math ? "math-fonts" : "fonts") << "/fetch.sh";
    }
  }
  explicit Face(std::vector<uint8_t> file, const GLAY_Allocator * a = nullptr) : bytes(std::move(file)) {
    GFNT_Error e{};
    if (gfnt_blob_create_memory(bytes.data(), bytes.size(), GFNT_BLOB_BORROWED, nullptr, nullptr, &blob, nullptr) != GFNT_OK || !load(&e, a)) {
      ADD_FAILURE() << "A made font cannot be loaded: " << (e.message ? e.message : "?");
    }
  }
  bool load(GFNT_Error * e = nullptr, const GLAY_Allocator * a = nullptr) {
    return gfnt_face_load(blob, 0, nullptr, a, &face, e) == GFNT_OK;
  }
  ~Face() {
    gfnt_face_free(face);
    gfnt_blob_destroy(blob);
  }
  Face(const Face &) = delete;
  Face & operator=(const Face &) = delete;
};

/** The face of a file of third_party/fonts/math, never NULL: without it the program fails and ends here, with the message
 * that names the script to run, as what is asked for a face has no answer to give and layout would read a null one. */
inline const GFNT_Face * pinned(const std::string & name) {
  static std::map<std::string, std::unique_ptr<Face>> kept; // until the process ends
  std::unique_ptr<Face> & f = kept[name];
  if (!f) {
    f = std::make_unique<Face>("third_party/fonts/math/" + name);
    if (!f->face) {
      std::exit(EXIT_FAILURE);
    }
  }
  return f->face;
}

struct Bytes {
  std::vector<uint8_t> b;
  void u8(uint32_t v) { b.push_back(static_cast<uint8_t>(v)); }
  void u16(int64_t v) {
    u8(static_cast<uint32_t>(v >> 8) & 255u);
    u8(static_cast<uint32_t>(v) & 255u);
  }
  void u32(int64_t v) {
    u16(v >> 16);
    u16(v & 0xFFFF);
  }
  void put16(size_t at, size_t v) {
    b.at(at) = static_cast<uint8_t>(v >> 8);
    b.at(at + 1) = static_cast<uint8_t>(v);
  }
  void add(const Bytes & o) { b.insert(b.end(), o.b.begin(), o.b.end()); }
  size_t size() const { return b.size(); }
};

struct Glyph {
  int advance = 0;
  int bottom = 0, top = 0; // equal: no ink
  uint32_t character = 0;
};

struct Part {
  int start = 0, end = 0, advance = 0;
  bool extender = false;
  uint32_t glyph = 0;
};

struct Construction {
  bool vertical = true;
  uint32_t glyph = 0;
  std::vector<std::pair<uint32_t, int>> variants; // glyph, advanceMeasurement
  std::vector<Part> parts;                        // none: no assembly
  int italic = 0;
};

/** The kerning of one glyph at one corner: `values` has one more than `heights`. */
struct Kern {
  std::vector<int> heights, values;
};

struct Font {
  std::vector<Glyph> glyphs{Glyph{}};
  bool math = false;
  std::vector<int> constants;     // 56 of them, or none: a MathConstants offset of 0
  std::map<uint32_t, int> italic; // MathItalicsCorrectionInfo
  std::map<uint32_t, int> accent; // MathTopAccentAttachment
  std::map<uint32_t, std::map<int, Kern>> kerns; // MathKernInfo: by glyph and corner, in the order of the record
  bool variants = false;          // a MathVariants
  int overlap = 0;                // minConnectorOverlap
  std::vector<Construction> constructions;
  size_t cut = 0;                 // when not 0: MATH ends after this many bytes
  std::map<uint32_t, uint32_t> rtlm; // a GSUB with this feature: a glyph and its variant
  std::string rtlm_script = "math";  // the one script it is under
  size_t rtlm_cut = 0;               // when not 0: GSUB ends after this many bytes
  std::map<uint32_t, std::vector<uint32_t>> ssty; // in place of `rtlm`: a GSUB with this feature, a glyph's alternates
  bool os2 = false, post = false;
  int x_height = 0, subscript = 0, superscript = 0, underline = 0;

  uint32_t add(int advance, int bottom, int top, uint32_t character = 0) {
    glyphs.push_back({advance, bottom, top, character});
    return static_cast<uint32_t>(glyphs.size() - 1);
  }

  static Bytes coverage(const std::vector<uint32_t> & ids) {
    Bytes c;
    c.u16(1);
    c.u16(static_cast<int64_t>(ids.size()));
    for (uint32_t g : ids) {
      c.u16(g);
    }
    return c;
  }

  static Bytes values(const std::map<uint32_t, int> & m) {
    Bytes t;
    std::vector<uint32_t> ids;
    t.u16(static_cast<int64_t>(4 + 4 * m.size()));
    t.u16(static_cast<int64_t>(m.size()));
    for (const auto & [g, v] : m) {
      ids.push_back(g);
      t.u16(v);
      t.u16(0);
    }
    t.add(coverage(ids));
    return t;
  }

  static Bytes construction(const Construction & c) {
    Bytes t;
    t.u16(c.parts.empty() ? 0 : static_cast<int64_t>(4 + 4 * c.variants.size()));
    t.u16(static_cast<int64_t>(c.variants.size()));
    for (const auto & [g, size] : c.variants) {
      t.u16(g);
      t.u16(size);
    }
    if (!c.parts.empty()) {
      t.u16(c.italic);
      t.u16(0);
      t.u16(static_cast<int64_t>(c.parts.size()));
      for (const Part & p : c.parts) {
        t.u16(p.glyph);
        t.u16(p.start);
        t.u16(p.end);
        t.u16(p.advance);
        t.u16(p.extender ? 1 : 0);
      }
    }
    return t;
  }

  Bytes math_table() const {
    Bytes t;
    t.u32(0x00010000);
    t.u16(0);
    t.u16(0);
    t.u16(0);
    if (!constants.empty()) {
      t.put16(4, t.size());
      for (size_t i = 0; i < constants.size(); i++) {
        t.u16(constants[i]);
        if (i >= 4 && i < 55) {
          t.u16(0); // no Device table
        }
      }
    }
    if (!italic.empty() || !accent.empty() || !kerns.empty()) {
      const size_t at = t.size();
      t.put16(6, at);
      for (int i = 0; i < 4; i++) {
        t.u16(0);
      }
      if (!italic.empty()) {
        t.put16(at, t.size() - at);
        t.add(values(italic));
      }
      if (!accent.empty()) {
        t.put16(at + 2, t.size() - at);
        t.add(values(accent));
      }
      if (!kerns.empty()) {
        const size_t info = t.size();
        std::vector<uint32_t> ids;
        size_t record = info + 4;
        t.put16(at + 6, info - at);
        t.u16(0);
        t.u16(static_cast<int64_t>(kerns.size()));
        for (size_t i = 0; i < 4 * kerns.size(); i++) {
          t.u16(0);
        }
        for (const auto & [g, corners] : kerns) {
          ids.push_back(g);
          for (const auto & [corner, k] : corners) {
            t.put16(record + 2 * static_cast<size_t>(corner), t.size() - info);
            t.u16(static_cast<int64_t>(k.heights.size()));
            for (const std::vector<int> * list : {&k.heights, &k.values}) {
              for (int v : *list) {
                t.u16(v);
                t.u16(0);
              }
            }
          }
          record += 8;
        }
        t.put16(info, t.size() - info);
        t.add(coverage(ids));
      }
    }
    if (variants) {
      const size_t at = t.size();
      std::vector<const Construction *> order;
      std::vector<uint32_t> ids[2];
      t.put16(8, at);
      for (int axis = 0; axis < 2; axis++) {
        std::vector<const Construction *> of;
        for (const Construction & c : constructions) {
          if (c.vertical == (axis == 0)) {
            of.push_back(&c);
          }
        }
        std::sort(of.begin(), of.end(), [](const Construction * a, const Construction * b) { return a->glyph < b->glyph; });
        for (const Construction * c : of) {
          order.push_back(c);
          ids[axis].push_back(c->glyph);
        }
      }
      t.u16(overlap);
      t.u16(0);
      t.u16(0);
      t.u16(static_cast<int64_t>(ids[0].size()));
      t.u16(static_cast<int64_t>(ids[1].size()));
      for (size_t i = 0; i < order.size(); i++) {
        t.u16(0);
      }
      for (size_t axis = 0; axis < 2; axis++) {
        if (!ids[axis].empty()) {
          t.put16(at + 2 + 2 * axis, t.size() - at);
          t.add(coverage(ids[axis]));
        }
      }
      for (size_t i = 0; i < order.size(); i++) {
        t.put16(at + 10 + 2 * i, t.size() - at);
        t.add(construction(*order[i]));
      }
    }
    if (cut) {
      t.b.resize(cut);
    }
    return t;
  }

  // One script, `DFLT`, and one feature of one lookup of alternates (type 3).
  Bytes ssty_table() const {
    Bytes t;
    std::vector<uint32_t> ids;
    const auto tag = [&](const std::string & s) {
      for (char c : s) {
        t.u8(static_cast<uint8_t>(c));
      }
    };
    t.u32(0x00010000);
    for (int v : {10, 30, 44, 1}) {
      t.u16(v);
    }
    tag("DFLT");
    for (int v : {8, 4, 0, 0, 0xFFFF, 1, 0, 1}) {
      t.u16(v);
    }
    tag("ssty");
    for (int v : {8, 0, 1, 0, 1, 4, 3, 0, 1, 8, 1}) {
      t.u16(v);
    }
    const size_t at = t.size() - 2; // the subtable, whose format was the last number
    t.u16(0);
    t.u16(static_cast<int64_t>(ssty.size()));
    const size_t sets = t.size();
    for (size_t i = 0; i < ssty.size(); i++) {
      t.u16(0);
    }
    size_t i = 0;
    for (const auto & [from, to] : ssty) {
      ids.push_back(from);
      t.put16(sets + 2 * i++, t.size() - at);
      t.u16(static_cast<int64_t>(to.size()));
      for (uint32_t g : to) {
        t.u16(g);
      }
    }
    t.put16(at + 2, t.size() - at);
    t.add(coverage(ids));
    return t;
  }

  Bytes gsub_table() const {
    Bytes t;
    const auto tag = [&](const std::string & s) {
      for (char c : s) {
        t.u8(static_cast<uint8_t>(c));
      }
    };
    std::vector<uint32_t> ids;
    t.u32(0x00010000);
    t.u16(10); // ScriptList
    t.u16(30); // FeatureList
    t.u16(44); // LookupList
    t.u16(1);  // 10: one script, whose default language system has feature 0 and requires none
    tag(rtlm_script);
    for (int v : {8, 4, 0, 0, 0xFFFF, 1, 0}) {
      t.u16(v);
    }
    t.u16(1); // 30: one feature, of lookup 0
    tag("rtlm");
    for (int v : {8, 0, 1, 0}) {
      t.u16(v);
    }
    // 44: one lookup, a single substitution (type 1) of one subtable, format 2: a coverage and a glyph for each entry.
    for (int v : {1, 4, 1, 0, 1, 8, 2}) {
      t.u16(v);
    }
    t.u16(static_cast<int64_t>(6 + 2 * rtlm.size()));
    t.u16(static_cast<int64_t>(rtlm.size()));
    for (const auto & [from, to] : rtlm) {
      ids.push_back(from);
      t.u16(to);
    }
    t.add(coverage(ids));
    if (rtlm_cut) {
      t.b.resize(rtlm_cut);
    }
    return t;
  }

  std::vector<uint8_t> file() const {
    std::map<std::string, Bytes> tables;
    const int64_t n = static_cast<int64_t>(glyphs.size());
    Bytes &head = tables["head"], &hhea = tables["hhea"], &maxp = tables["maxp"], &hmtx = tables["hmtx"], &cmap = tables["cmap"],
          &loca = tables["loca"], &glyf = tables["glyf"];
    head.u32(0x00010000);
    head.u32(0x00010000);
    head.u32(0);
    head.u32(0x5F0F3CF5);
    head.u16(0);
    head.u16(1000);
    for (int i = 0; i < 4; i++) {
      head.u32(0);
    }
    for (int v : {0, -32768, 32767, 32767, 0, 8, 2, 1, 0}) {
      head.u16(v);
    }
    hhea.u32(0x00010000);
    for (int v : {800, -200, 0, 32767, 0, 0, 32767, 1, 0, 0, 0, 0, 0, 0, 0}) {
      hhea.u16(v);
    }
    hhea.u16(n);
    maxp.u32(0x00010000);
    maxp.u16(n);
    for (int v : {4, 1, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0}) {
      maxp.u16(v);
    }
    std::map<uint32_t, uint32_t> mapped;
    for (size_t i = 0; i < glyphs.size(); i++) {
      const Glyph & g = glyphs[i];
      hmtx.u16(g.advance);
      hmtx.u16(0);
      loca.u32(static_cast<int64_t>(glyf.size()));
      if (g.character) {
        mapped[g.character] = static_cast<uint32_t>(i);
      }
      if (g.bottom == g.top) {
        continue;
      }
      // One contour of four points on the curve: (0, bottom), (0, top), (100, top), (100, bottom).
      for (int v : {1, 0, g.bottom, 100, g.top, 3, 0}) {
        glyf.u16(v);
      }
      for (int i4 = 0; i4 < 4; i4++) {
        glyf.u8(1);
      }
      for (int v : {0, 0, 100, 0}) {
        glyf.u16(v);
      }
      for (int v : {g.bottom, g.top - g.bottom, 0, g.bottom - g.top}) {
        glyf.u16(v);
      }
      while (glyf.size() % 4) {
        glyf.u8(0);
      }
    }
    loca.u32(static_cast<int64_t>(glyf.size()));
    cmap.u16(0);
    cmap.u16(1);
    cmap.u16(3);
    cmap.u16(10);
    cmap.u32(12);
    cmap.u16(12);
    cmap.u16(0);
    cmap.u32(static_cast<int64_t>(16 + 12 * mapped.size()));
    cmap.u32(0);
    cmap.u32(static_cast<int64_t>(mapped.size()));
    for (const auto & [c, g] : mapped) {
      cmap.u32(c);
      cmap.u32(c);
      cmap.u32(g);
    }
    if (post) {
      Bytes & t = tables["post"];
      t.u32(0x00030000);
      t.u32(0);
      t.u16(-100);
      t.u16(underline);
      for (int i = 0; i < 5; i++) {
        t.u32(0);
      }
    }
    if (os2) {
      Bytes & t = tables["OS/2"];
      t.u16(2); // version
      for (int v : {500, 400, 5, 0, 650, 600, 0, subscript, 650, 600, 0, superscript, 50, 300, 0}) {
        t.u16(v);
      }
      for (int i = 0; i < 5; i++) {
        t.u16(0); // PANOSE
      }
      for (int i = 0; i < 4; i++) {
        t.u32(0);
      }
      t.u32(0x54455354);
      for (int v : {0, 0, 0, 800, -200, 0, 800, 200, 0, 0, 0, 0, x_height, 0, 0, 32, 0}) {
        t.u16(v);
      }
    }
    if (math) {
      tables["MATH"] = math_table();
    }
    if (!rtlm.empty()) {
      tables["GSUB"] = gsub_table();
    }
    if (!ssty.empty()) {
      tables["GSUB"] = ssty_table();
    }
    Bytes out;
    size_t at = 12 + 16 * tables.size();
    out.u32(0x00010000);
    out.u16(static_cast<int64_t>(tables.size()));
    for (int i = 0; i < 3; i++) {
      out.u16(0);
    }
    for (const auto & [tag, t] : tables) {
      for (char c : tag) {
        out.u8(static_cast<uint8_t>(c));
      }
      uint32_t sum = 0;
      for (size_t i = 0; i < t.size(); i++) {
        sum += static_cast<uint32_t>(t.b[i]) << (24 - 8 * (i % 4));
      }
      out.u32(sum);
      out.u32(static_cast<int64_t>(at));
      out.u32(static_cast<int64_t>(t.size()));
      at += (t.size() + 3) / 4 * 4;
    }
    for (const auto & entry : tables) {
      out.add(entry.second);
      while (out.size() % 4) {
        out.u8(0);
      }
    }
    return out.b;
  }
};

/** An allocator that counts what is live, and fails the `fail_at`th request (from 1; 0: none). */
struct Counting {
  GLAY_Allocator a{};
  size_t requests = 0, fail_at = 0, live = 0, bytes = 0, peak = 0;

  Counting() {
    a.ctx = this;
    a.malloc_fn = [](void * ctx, size_t n) { return static_cast<Counting *>(ctx)->take(nullptr, n); };
    a.calloc_fn = [](void * ctx, size_t n, size_t size) {
      void * p = static_cast<Counting *>(ctx)->take(nullptr, n * size);
      if (p) {
        std::fill_n(static_cast<unsigned char *>(p), n * size, static_cast<unsigned char>(0));
      }
      return p;
    };
    a.realloc_fn = [](void * ctx, void * p, size_t n) { return static_cast<Counting *>(ctx)->take(p, n); };
    a.free_fn = [](void * ctx, void * p) { static_cast<Counting *>(ctx)->give(p); };
  }
  void * take(void * old, size_t n) {
    if (++requests == fail_at) {
      return nullptr;
    }
    const size_t was = old ? *header(old) : 0;
    unsigned char * p = static_cast<unsigned char *>(std::realloc(old ? header(old) : nullptr, n + 16));
    if (!p) {
      return nullptr;
    }
    live += old ? 0 : 1;
    bytes += n - was;
    peak = std::max(peak, bytes);
    *reinterpret_cast<size_t *>(p) = n;
    return p + 16;
  }
  void give(void * p) {
    if (p) {
      live--;
      bytes -= *header(p);
      std::free(header(p));
    }
  }
  static size_t * header(void * p) { return reinterpret_cast<size_t *>(static_cast<unsigned char *>(p) - 16); }
  Counting(const Counting &) = delete;
  Counting & operator=(const Counting &) = delete;
};

} // namespace math_fonts

#endif // GHOTI_IO_GLAY_TESTS_MATH_FONTS_H
