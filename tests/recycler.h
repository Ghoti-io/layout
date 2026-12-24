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

// An allocator that hands a freed block back for the next of its size, overwritten: boxes made again are where the old ones were, and
// what is read through a pointer to a freed one is no box.

#ifndef GHOTI_IO_LAYOUT_TESTS_RECYCLER_H
#define GHOTI_IO_LAYOUT_TESTS_RECYCLER_H

#include "test_helpers.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

struct Recycler {
  static constexpr int kFreed = 0xDD;
  std::unordered_map<size_t, std::vector<void *>> idle;
  std::unordered_map<void *, size_t> sizes;
  GLAY_Allocator a{};
  Recycler() {
    a.ctx = this;
    a.malloc_fn = [](void * c, size_t n) { return static_cast<Recycler *>(c)->take(n); };
    a.calloc_fn = [](void * c, size_t n, size_t m) -> void * {
      return m && n > SIZE_MAX / m ? nullptr : std::memset(static_cast<Recycler *>(c)->take(n * m), 0, n * m);
    };
    a.realloc_fn = [](void * c, void * p, size_t n) -> void * {
      Recycler * r = static_cast<Recycler *>(c);
      void * q = r->take(n);
      if (p) {
        std::memcpy(q, p, std::min(n, r->sizes.at(p)));
        r->give(p);
      }
      return q;
    };
    a.free_fn = [](void * c, void * p) { static_cast<Recycler *>(c)->give(p); };
  }
  Recycler(const Recycler &) = delete;
  Recycler & operator=(const Recycler &) = delete;
  ~Recycler() {
    for (const auto & s : sizes) {
      std::free(s.first);
    }
  }
  void * take(size_t n) {
    n = n ? n : 1;
    std::vector<void *> & of = idle[n];
    if (!of.empty()) {
      void * p = of.back();
      of.pop_back();
      return p;
    }
    void * p = std::malloc(n);
    if (!p) {
      std::abort();
    }
    sizes[p] = n;
    return p;
  }
  void give(void * p) {
    if (p) {
      const size_t n = sizes.at(p);
      std::memset(p, kFreed, n);
      idle[n].push_back(p);
    }
  }
};

// One for the whole program, or NULL, the default allocator, under AddressSanitizer and Valgrind: they see a read of a freed block
// themselves, and would not see one of a block that is kept here.
inline const GLAY_Allocator * recycled() {
#if defined(__SANITIZE_ADDRESS__)
  return nullptr;
#else
  static Recycler * const all = [] {
    const char * preload = std::getenv("LD_PRELOAD");
    return preload && std::strstr(preload, "vgpreload") ? nullptr : new Recycler;
  }();
  return all ? &all->a : nullptr;
#endif
}

// A context whose memory is recycled().
struct RecycledContext : Context {
  // `promised`: GLAY_ContextOptions::restyles_reported and check_restyles.
  explicit RecycledContext(const Page & p, bool strict = true, GLAY_DocumentMode mode = GLAY_DOCUMENT_NO_QUIRKS, bool promised = false)
      : Context(p, strict, mode, glay_test_fonts(true), nullptr, false, 0, recycled(), promised) {
  }
};

#endif // GHOTI_IO_LAYOUT_TESTS_RECYCLER_H
