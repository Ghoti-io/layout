# Ghoti.io Layout

A box layout engine: a styled tree goes in and positioned fragments come out,
by the CSS rules for block, inline, flex, grid and table layout. It is meant to
work with no window and no GPU, for a program that only needs to measure as
much as for one that draws. Drawing is the work of a separate library,
[layout-paint](https://github.com/Ghoti-io/layout-paint). It is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

**No formatting context is implemented yet.** What is built is the contract
every formatting context is written against; nothing lays out a document. Do
not depend on it yet. [documentation/design.md](documentation/design.md) says
how it works and why.

## What it is to hold

- Taking a styled tree and a containing size, and producing a tree of
  positioned fragments.
- Block and inline formatting, with line and paragraph layout from
  [layout-inline](https://github.com/Ghoti-io/layout-inline).
- Positioning, flex, grid, floats, tables, multi-column and fragmentation.
- Reading documents and their computed styles through
  [markup](https://github.com/Ghoti-io/markup).

## What is implemented

- The length unit, `GLAY_Unit` (`unit.h`): 1/64 px in 32 bits, saturating,
  with the rounding of each source of a length named.
- The limits record and error detail (`limits.h`, `error.h`): every resource a
  tree can make large has a named limit and a distinct error.
- The constraint space and the dependency report (`space.h`, `deps.h`), and the
  one logical-to-physical mapping of writing modes (`geometry.h`).
- Immutable, reference-counted fragments and break tokens, and the layout and
  measure results that carry their own cache key (`fragment.h`).
- The box tree, the table of functions a layout mode supplies, and the run
  that executes modes on a heap stack and checks every step against the
  contract (`box.h`, `run.h`, `driver.h`).
- `glay_version_string()`, `glay_version_number()`, `GLAY_Result` and
  `glay_result_string()`, and `GLAY_Allocator` (cutil's `GCU_Allocator`).

There is no fuzzer yet, because nothing here reads a document.

## Example

```c
#include <ghoti.io/layout/layout.h>
#include <stdio.h>

int main(void) {
  printf("%s\n", glay_version_string());
  return 0;
}
```

Once the library is installed, pkg-config carries the include path, the
library and its dependencies:

```bash
cc -o show show.c $(pkg-config --cflags --libs ghoti.io-layout-0)
```

The module name ends in the major version.

## Building

The library is C17; its tests are C++20 and use GoogleTest.
[cutil](https://github.com/Ghoti-io/cutil),
[markup](https://github.com/Ghoti-io/markup) and
[layout-inline](https://github.com/Ghoti-io/layout-inline), with what they
depend on, must already be installed where pkg-config can see them. A
dependency it cannot find is a hard error naming the fix.

```bash
make
make test
sudo make install
```

`make test` reads pinned third-party data from `third_party/`, which
`tools/fonts/fetch.sh` (the test fonts), `tools/cldr/fetch.sh` (the CLDR
quotation marks the generated table is checked against) and
`tools/math/fetch.sh` (MathML Core's operator tables, the same) put there; each
checks what it fetches against the SHA-256 it pins.

Pass `PREFIX=` to every `make` command to build against, and install into, a
prefix of your own. If a dependency is installed under a different prefix, add
its `share/pkgconfig` to `PKG_CONFIG_PATH`, and pass
`EXTRA_LDFLAGS=-Wl,-rpath,<that prefix>/lib/ghoti.io` so that the built
programs find it at run time.

| Target | What it does |
| --- | --- |
| `make test` | The unit tests, the symbol and build checks, and the example |
| `make test-asan` | The unit tests under AddressSanitizer and UBSan |
| `make test-tsan` | The unit tests under ThreadSanitizer (needs a cutil built with it) |
| `make test-valgrind` | The unit tests under Valgrind |
| `make coverage` | Line coverage, per file |
| `make examples` | `examples/version.c` |
| `make docs` | The Doxygen manual, into `./docs` |

`make help` lists the rest.

## Dependencies

Found through pkg-config and named in the installed `.pc` file.

- [ghoti.io-cutil](https://github.com/Ghoti-io/cutil): the allocator.
- [ghoti.io-markup](https://github.com/Ghoti-io/markup): the writing-mode
  mapping, and the documents and styles the engine will read.
- [ghoti.io-layout-inline](https://github.com/Ghoti-io/layout-inline): line
  layout. No source file uses it yet, so the shared library does not link it.

This library declares no `shape-*` dependency and none is to be added: what it
produces is geometry, not pictures. The dependencies of the libraries above are
their own, and pkg-config lists them with theirs.

## Status

Version 0.0.0, with no formatting context yet. Linux is the platform it has been built on; the macOS
and Windows branches of the Makefile have not been run.

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of. The quotation marks `quotes: auto` uses are generated from Unicode
CLDR data under the Unicode License v3; [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
carries its notice.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
