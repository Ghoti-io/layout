# Ghoti.io Layout.
#
# The test-executable rules take the static archive as a normal prerequisite,
# because the recipe links it, and the shared library as an order-only one,
# because check-symbols wants it and the tests do not link it.

SUITE := ghoti.io
PROJECT := layout

# The libraries this one depends on.  Each is found by pkg-config and is a hard
# error when it is not.  `markup` gives the writing-mode mapping (geometry.c) and
# the styles; `layout-inline` sets inline formatting contexts' lines (inline.c),
# in the faces `font` gives (the caller's GLAY_Fonts table names them); `unicode`
# gives the word-list segmenter for Thai, Lao, Khmer and Myanmar line breaks;
# `math` gives the same bits on every host for the trigonometry of transforms
# (transform.c) and the square root of a rotation's axis.
DEPS := cutil unicode markup layout-inline font math

# The Ghoti libraries this one may include or link (check-edges): exactly DEPS, never more, so an
# edge is allowed only once the suite manifest declares it.
# No exemption from check-libm: the engine's arithmetic is integer, its floating point (transforms)
# goes through `math`, and libm's implementations differ by platform.
EDGES_ALLOWED := cutil|unicode|markup|layout-inline|font|math
LIBM_EXEMPT := no

BUILD ?= release
MAJOR_VERSION := 0
MINOR_VERSION := 0.0
VERSION_MINOR_ONLY := $(word 1,$(subst ., ,$(MINOR_VERSION)))
VERSION_PATCH_ONLY := $(or $(word 2,$(subst ., ,$(MINOR_VERSION))),0)
VERSION := $(MAJOR_VERSION).$(MINOR_VERSION)

# Names this build everywhere: the .pc file, the install directory, the soname
# and the symbol token. Defaults to the major version. Override for a build
# that wants its own identity: make BRANCH=-dev
BRANCH ?= -$(MAJOR_VERSION)

ifeq ($(BRANCH),-$(MAJOR_VERSION))
VERSION_STRING := $(VERSION)
else
VERSION_STRING := $(VERSION)$(BRANCH)
endif

# override: BRANCH may have come from the command line, and a command-line
# variable otherwise beats a plain assignment. Without it, `make BRANCH=-dev
# BUILD=debug` produced a debug build carrying the release token.
ifeq ($(BUILD),debug)
    override BRANCH := $(BRANCH)-debug
    override VERSION_STRING := $(VERSION_STRING)-debug
endif

# Decided here, before the platform rewrite below. `BUILD := linux/$(BUILD)`
# is a plain assignment, so a command-line BUILD=debug stays "debug" and an
# environment BUILD=debug becomes "linux/debug". Testing it up here is true
# in both cases. Release is -O2 because that is what ships.
ifeq ($(BUILD),debug)
OPT_CFLAGS := -O0
else
OPT_CFLAGS := -O2
endif

# The shared object records only the libraries it uses a symbol from.
# pkg-config --libs of a dependency lists that dependency's own dependencies
# too, and without this they would all appear in NEEDED.
ifeq ($(shell uname -s),Linux)
AS_NEEDED := -Wl,--as-needed
else
AS_NEEDED :=
endif

BASE_NAME := lib$(SUITE)-$(PROJECT)$(BRANCH).so
LIBVER_SYMBOL := $(shell echo "ghotiio_$(PROJECT)$(BRANCH)" | sed 's/[.-]/_/g')
BASE_NAME_PREFIX := lib$(SUITE)-$(PROJECT)$(BRANCH)
SO_NAME := $(BASE_NAME).$(MAJOR_VERSION)
STATIC_TARGET := $(BASE_NAME_PREFIX).a
ENV_VARS :=

# Do not assign PKG_CONFIG_PATH. Make exports an inherited variable with
# whatever value the makefile last gave it, so overwriting it handed every
# sub-make a different path from the parent's.
PKG_CONFIG_PATH_ENV := $(PKG_CONFIG_PATH)

UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S), Linux)
	OS_NAME := Linux
	LIB_EXTENSION := so
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG := -Wl,-soname,$(SO_NAME)
	TARGET := $(SO_NAME).$(MINOR_VERSION)
	EXE_EXTENSION :=
	PC_INSTALL_PATH := /usr/local/share/pkgconfig
	INCLUDE_INSTALL_PATH := /usr/local/include
	LIB_INSTALL_PATH := /usr/local/lib
	PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
	override BUILD := linux/$(BUILD)

else ifeq ($(UNAME_S), Darwin)
	OS_NAME := Mac
	LIB_EXTENSION := dylib
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG := -Wl,-install_name,$(BASE_NAME_PREFIX).dylib
	TARGET := $(BASE_NAME_PREFIX).dylib
	EXE_EXTENSION :=
	PC_INSTALL_PATH := /usr/local/share/pkgconfig
	INCLUDE_INSTALL_PATH := /usr/local/include
	LIB_INSTALL_PATH := /usr/local/lib
	PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
	override BUILD := mac/$(BUILD)

# TODO(windows): the Windows branches in this file have never been run for this
# library.
else ifeq ($(findstring MINGW32_NT,$(UNAME_S)),MINGW32_NT)
	OS_NAME := Windows
	LIB_EXTENSION := dll
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG = -Wl,--out-implib,$(APP_DIR)/$(BASE_NAME_PREFIX).dll.a
	TARGET := $(BASE_NAME_PREFIX).dll
	EXE_EXTENSION := .exe
	PC_INSTALL_PATH := /mingw32/lib/pkgconfig
	INCLUDE_INSTALL_PATH := /mingw32/include
	LIB_INSTALL_PATH := /mingw32/lib
	BIN_INSTALL_PATH := /mingw32/bin
	PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
	PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
	override BUILD := win32/$(BUILD)

else ifeq ($(findstring MINGW64_NT,$(UNAME_S)),MINGW64_NT)
	OS_NAME := Windows
	LIB_EXTENSION := dll
	OS_SPECIFIC_CXX_FLAGS := -shared
	OS_SPECIFIC_LIBRARY_NAME_FLAG = -Wl,--out-implib,$(APP_DIR)/$(BASE_NAME_PREFIX).dll.a
	TARGET := $(BASE_NAME_PREFIX).dll
	EXE_EXTENSION := .exe
	PC_INSTALL_PATH := /mingw64/lib/pkgconfig
	INCLUDE_INSTALL_PATH := /mingw64/include
	LIB_INSTALL_PATH := /mingw64/lib
	BIN_INSTALL_PATH := /mingw64/bin
	PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
	PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
	override BUILD := win64/$(BUILD)

else
    $(error Unsupported OS: $(UNAME_S))
endif

ifdef PREFIX
INCLUDE_INSTALL_PATH := $(PREFIX)/include
LIB_INSTALL_PATH := $(PREFIX)/lib
BIN_INSTALL_PATH := $(PREFIX)/bin
PC_INSTALL_PATH := $(PREFIX)/share/pkgconfig
ifeq ($(OS_NAME), Windows)
PC_INCLUDE_DIR = $(shell cygpath -m $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH))
PC_LIB_DIR = $(shell cygpath -m $(LIB_INSTALL_PATH)/$(SUITE))
else
PC_INCLUDE_DIR := $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
PC_LIB_DIR := $(LIB_INSTALL_PATH)/$(SUITE)
endif
LDCONF_INSTALL_PATH :=
endif

PKG_CONFIG_LOOKUP_PATH := $(if $(PKG_CONFIG_PATH_ENV),$(PKG_CONFIG_PATH_ENV):)$(PC_INSTALL_PATH)

CC := cc

# On 32-bit x86 a double is computed in SSE, not in the x87 stack, whose 80-bit registers round a
# sum twice; the conversions from a computed length must give the same bits everywhere.
# -ffp-contract=off is named, not inherited: a fused multiply-add rounds once where the code rounds
# twice. tools/check-fp-contract.sh fails when a compile-flag set lacks it, and
# tools/check-no-x87.sh when an object holds an x87 instruction.
# The compiler is asked what it builds for, not the machine it runs on: a cross
# compiler and `CC="gcc -m32"` on a 64-bit host need the flags too
# (tools/check-arch-flags.sh).
ARCH_FP_FLAGS := $(if $(shell $(CC) $(EXTRA_CFLAGS) -dM -E -x c /dev/null 2>/dev/null | grep -w __i386__),-msse2 -mfpmath=sse)

CXX := g++
CXXFLAGS := -pedantic-errors -Wall -Wextra -Werror -Wno-error=unused-function -Wfatal-errors -std=c++20 -O1 -g -ffp-contract=off $(ARCH_FP_FLAGS) $(EXTRA_CXXFLAGS)
# -Wstrict-aliasing=1 and -fstrict-aliasing, named rather than inherited.
# -Wall sets the aliasing warning to level 3, which is silent on the probe
# check-aliasing compiles. An explicit level beats -Wall from either side.
# -fstrict-aliasing is off below -O2 unless named, so a debug or coverage
# tree would otherwise have the warning armed and the assumption off.
# The probe is a pointer parameter stored through a second variable: that
# shape is reported at level 1 and silent at 0, 2, and 3. Do not simplify it
# to `*(int *)&local`, which fires at every level from 1 up and certifies
# nothing. check-aliasing is the measurement.
CFLAGS := -pedantic-errors -Wall -Wextra -Werror -Wfloat-conversion -fstrict-aliasing -Wstrict-aliasing=1 -Wno-error=unused-function -Wfatal-errors -std=c17 $(OPT_CFLAGS) -ffp-contract=off -fno-math-errno $(ARCH_FP_FLAGS) -g $(EXTRA_CFLAGS)
ifeq ($(OS_NAME), Windows)
CFLAGS += -DGLAY_STATIC
CXXFLAGS += -DGLAY_STATIC
endif
LIB_CFLAGS := $(CFLAGS) -fvisibility=hidden -DGLAY_BUILD $(EXTRA_CFLAGS)
LDFLAGS := -L /usr/lib -lstdc++ -lm $(EXTRA_LDFLAGS)
ifdef PREFIX
LDFLAGS += -Wl,-rpath,$(LIB_INSTALL_PATH)/$(SUITE)
ifeq ($(OS_NAME), Windows)
export PATH := $(BIN_INSTALL_PATH):$(PATH)
endif
endif

BUILD_DIR := ./build/$(BUILD)
OBJ_DIR := $(BUILD_DIR)/objects
FLAGS_STAMP := $(OBJ_DIR)/.flags
GEN_DIR := $(BUILD_DIR)/generated
APP_DIR := $(BUILD_DIR)/apps

ifeq ($(UNAME_S), Linux)
	LIB_CFLAGS += -fPIC
endif

INCLUDE := -I include/ -I $(GEN_DIR)/

# libver-gen writes the generated header, which needs no dependency.
DEPLESS_GOALS := docs docs-pdf clean cloc help libver-gen
ifeq ($(filter-out $(DEPLESS_GOALS),$(or $(MAKECMDGOALS),all)),)
SKIP_DEP_CHECK := 1
endif

# The names carry $(BRANCH). ghoti.io-cutil never matches the installed file.
DEP_PCS := $(foreach d,$(DEPS),ghoti.io-$(d)$(BRANCH))
$(foreach pc,$(DEP_PCS),$(if $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --exists $(pc) 2>/dev/null && echo yes),,$(if $(SKIP_DEP_CHECK),,$(error $(pc) was not found by pkg-config. Build and install the suite's libraries in dependency order into a local prefix (the suite repository's install.sh does it), then pass the same PREFIX here - or point PKG_CONFIG_PATH at the directory holding its .pc file. There is deliberately no sibling-checkout fallback.))))
DEP_CFLAGS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --cflags $(DEP_PCS) 2>/dev/null)
DEP_LIBS := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs $(DEP_PCS) 2>/dev/null)
INCLUDE += $(DEP_CFLAGS)

SOURCES := $(shell find src -type f -name '*.c')
LIBOBJECTS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(SOURCES))

TESTFLAGS := `PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --libs --cflags gtest`

# coverage clears this: --coverage links the gcov runtime, whose mangle_path
# check-symbols is right to reject in a shipping library.
TEST_GATES ?= check-symbols check-aliasing check-stamps check-unit-ops check-percent check-scale check-styles examples check-arch-flags check-fp-contract check-edges check-libm check-no-x87 check-gates check-ledger check-corpus check-layout-runner check-sections check-seeds fuzz-replay check-sanitizer-build check-fonts check-math-fonts check-cldr check-math-operators check-work

VALGRIND_FLAGS := --leak-check=full --show-leak-kinds=definite,indirect,possible --track-origins=yes --error-exitcode=1

TEST_HELPER_SRC := $(wildcard tests/test_helpers.cpp)
TEST_HELPER_OBJ := $(patsubst tests/%.cpp,$(OBJ_DIR)/tests/%.o,$(TEST_HELPER_SRC))

# The archive, not the shared library: a static link resolves hidden symbols.
# --whole-archive because a constructor-registered object would otherwise be
# dropped. The archive is a normal prerequisite of every test, so a clean
# tree builds it; the .so is order-only because check-symbols wants it and
# the tests do not link it.
SELF_LIBRARY := -Wl,--whole-archive $(APP_DIR)/$(STATIC_TARGET) -Wl,--no-whole-archive $(DEP_LIBS)

ifeq ($(OS_NAME), Windows)
TEST_LDFLAGS := -Wl,--wrap=__mingw_fprintf
else
TEST_LDFLAGS :=
endif

TEST_PAIRS := $(shell find tests -type f -name 'test_*.cpp' 2>/dev/null | sort | grep -v test_helpers | while read f; do \
	echo "$$f|$$(basename "$$f" .cpp | sed 's/test_/test/; s/^test\([a-z]\)/test\U\1/')"; done)
TEST_SOURCES := $(foreach pair,$(TEST_PAIRS),$(word 1,$(subst |, ,$(pair))))
TEST_NAMES := $(foreach pair,$(TEST_PAIRS),$(word 2,$(subst |, ,$(pair))))
TEST_EXECUTABLES := $(addprefix $(APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(TEST_NAMES)))

EXAMPLE_SOURCES := $(shell find examples -type f -name '*.c' 2>/dev/null)
EXAMPLES := $(patsubst examples/%.c,$(APP_DIR)/examples/%$(EXE_EXTENSION),$(EXAMPLE_SOURCES))

all: $(APP_DIR)/$(TARGET) $(APP_DIR)/$(STATIC_TARGET) ## Build shared + static libraries

TEST_DEPFILES := $(foreach pair,$(TEST_PAIRS),$(OBJ_DIR)/tests/$(basename $(notdir $(word 1,$(subst |, ,$(pair))))).d)
DEPFILES := $(LIBOBJECTS:.o=.d) $(TEST_HELPER_OBJ:.o=.d) $(TEST_DEPFILES)
-include $(DEPFILES)

LIBVER_GEN := $(GEN_DIR)/ghoti.io/$(PROJECT)/libver_gen.h

.PHONY: force-libver
force-libver:

$(LIBVER_GEN): force-libver
	@if [ -z "$(LIBVER_SYMBOL)" ]; then \
		printf "### LIBVER_SYMBOL is empty ###\n" >&2; \
		printf "Every exported symbol would lose its version namespace.\n" >&2; \
		exit 1; \
	fi
	@mkdir -p $(@D)
	@printf '%s\n' \
		'// Generated by the Makefile. Do not edit; it is written from the Makefile'"'"'s BRANCH.' \
		'#ifndef GHOTI_IO_GLAY_LIBVER_GEN_H' \
		'#define GHOTI_IO_GLAY_LIBVER_GEN_H' \
		'' \
		'/** The symbol namespace for this build, from the Makefile'"'"'s BRANCH. */' \
		'#define GHOTIIO_LAYOUT_NAME $(LIBVER_SYMBOL)' \
		'' \
		'/** Human-readable version of this build. */' \
		'#define GHOTIIO_LAYOUT_VERSION "$(VERSION_STRING)"' \
		'' \
		'/** The same version as three integers. */' \
		'#define GHOTIIO_LAYOUT_VERSION_MAJOR $(MAJOR_VERSION)' \
		'#define GHOTIIO_LAYOUT_VERSION_MINOR $(VERSION_MINOR_ONLY)' \
		'#define GHOTIIO_LAYOUT_VERSION_PATCH $(VERSION_PATCH_ONLY)' \
		'' \
		'#endif // GHOTI_IO_GLAY_LIBVER_GEN_H' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

libver-gen: $(LIBVER_GEN) ## Write the generated version header (needs no dependency)

$(OBJ_DIR)/%.o: src/%.c $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(LIB_CFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(APP_DIR)/$(TARGET): $(LIBOBJECTS)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -shared -o $@ $^ $(LDFLAGS) $(AS_NEEDED) $(DEP_LIBS) $(OS_SPECIFIC_LIBRARY_NAME_FLAG)
ifeq ($(OS_NAME), Linux)
	@ln -f -s $(TARGET) $(APP_DIR)/$(SO_NAME)
	@ln -f -s $(SO_NAME) $(APP_DIR)/$(BASE_NAME)
endif

$(APP_DIR)/$(STATIC_TARGET): $(LIBOBJECTS)
	@mkdir -p $(@D)
	@rm -f $@
	ar rcs $@ $^

ifneq ($(TEST_HELPER_SRC),)
$(TEST_HELPER_OBJ): $(TEST_HELPER_SRC) $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@
endif

$(OBJ_DIR)/tests/%.o: tests/%.cpp $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(OBJ_DIR)/tests/%.o: tests/unit/%.cpp $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

define test-executable-rule
TEST_OBJ_$1 := $(OBJ_DIR)/tests/$(basename $(notdir $1)).o

$(APP_DIR)/$2$(EXE_EXTENSION): $$(TEST_OBJ_$1) $(TEST_HELPER_OBJ) \
		$(APP_DIR)/$(STATIC_TARGET) | $(APP_DIR)/$(TARGET)
	@mkdir -p $$(@D)
	$(CXX) $(CXXFLAGS) -o $$@ $$(TEST_OBJ_$1) $(TEST_HELPER_OBJ) $(LDFLAGS) $(TEST_LDFLAGS) $(SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),\
	$(eval $(call test-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair))))))

$(APP_DIR)/examples/%$(EXE_EXTENSION): examples/%.c $(APP_DIR)/$(STATIC_TARGET) \
		$(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(DEP_LIBS)

# The property ledger (design.md §9): pin-dump prints markup's installed property list, and the generator
# turns it and tools/ledger/rules.tsv into the ledger. `make ledger` regenerates it; check-ledger proves the
# generator refuses each planted defect, then fails if the ledger is not what the installed pin gives.
PIN_DUMP := $(APP_DIR)/tools/pin-dump$(EXE_EXTENSION)

$(PIN_DUMP): tools/ledger/pin-dump.c $(FLAGS_STAMP)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ $< $(LDFLAGS) $(DEP_LIBS)

ledger: $(PIN_DUMP) ## Regenerate the property ledger from the installed markup pin
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(PIN_DUMP) > $(BUILD_DIR)/pin.tsv
	python3 tools/ledger/gen-ledger.py --pin $(BUILD_DIR)/pin.tsv --rules tools/ledger/rules.tsv \
		--implemented tools/ledger/implemented.tsv --inc src/core/property_ledger.inc --md documentation/property-ledger.md

# The corpus (design.md §11): answers lays out every case through the layout context, in each browser's environment
# (its scrollbars, which its recording's header carries), and corpus.py scores what it writes against the browsers'
# recordings and the rulings.
CORPUS_ANSWERS := $(APP_DIR)/tools/answers$(EXE_EXTENSION)

# The fonts the corpus answers and the unit tests set text in: every file tools/fonts/FONTS pins, which
# tools/fonts/fetch.sh puts in third_party/fonts/. A file that is missing or does not hash as pinned fails here, naming
# the fetch, rather than failing the tests that set text in it one by one.
FONTS_DIR ?= third_party/fonts
AHEM := $(FONTS_DIR)/Ahem.ttf

check-fonts: ## Fail unless every pinned font is in third_party/fonts (tools/fonts/fetch.sh)
	@grep -v '^#' tools/fonts/FONTS | grep -v '^$$' | while IFS='	' read -r name family want source license; do \
	  test -f $(FONTS_DIR)/$$name || { printf 'check-fonts: %s is missing: run tools/fonts/fetch.sh\n' "$(FONTS_DIR)/$$name" >&2; exit 1; }; \
	  got=$$(sha256sum $(FONTS_DIR)/$$name | cut -d' ' -f1); \
	  if [ "$$got" != "$$want" ]; then printf 'check-fonts: %s hashes %s, pinned %s: run tools/fonts/fetch.sh\n' "$(FONTS_DIR)/$$name" "$$got" "$$want" >&2; exit 1; fi; \
	done

check-math-fonts: ## Fail unless every pinned math font is in third_party/fonts/math (tools/math-fonts/fetch.sh)
	@grep -v '^#' tools/math-fonts/FONTS | grep -v '^$$' | while IFS='	' read -r name want source license; do \
	  test -f $(FONTS_DIR)/math/$$name || { printf 'check-math-fonts: %s is missing: run tools/math-fonts/fetch.sh\n' "$(FONTS_DIR)/math/$$name" >&2; exit 1; }; \
	  got=$$(sha256sum $(FONTS_DIR)/math/$$name | cut -d' ' -f1); \
	  if [ "$$got" != "$$want" ]; then printf 'check-math-fonts: %s hashes %s, pinned %s: run tools/math-fonts/fetch.sh\n' "$(FONTS_DIR)/math/$$name" "$$got" "$$want" >&2; exit 1; fi; \
	done

# The quotation marks of `quotes: auto` (src/flow/quotes_cldr.c), generated by tools/cldr/gen_quotes.py from the CLDR
# data tools/cldr/fetch.sh puts in third_party/cldr/. Fails, naming the fetch, when that data is missing or does not
# match tools/cldr/MANIFEST, and with a summary of the difference when the table is not what the generator writes.
check-cldr: ## Fail unless src/flow/quotes_cldr.c is what tools/cldr/gen_quotes.py writes from third_party/cldr
	@python3 -I tools/cldr/gen_quotes.py --check

# MathML Core's operator dictionary (src/math/dict_table.c, and tests/data/math/operators.tsv for the tests), generated by
# tools/math/gen_operators.py from the tables tools/math/fetch.sh puts in third_party/mathml/. Fails when that data is
# missing or not what tools/math/SOURCES pins, when the text's tables or the web platform tests disagree in a way the
# generator does not list, when a defect planted in one of them goes unseen, and when a generated file is out of date.
check-math-operators: ## Fail unless the operator dictionary is what tools/math/gen_operators.py writes from third_party/mathml
	@python3 -I tools/math/gen_operators.py --check

$(CORPUS_ANSWERS): tools/corpus/answers.c $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP) | $(APP_DIR)/$(TARGET) $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE) -o $@ $< $(LDFLAGS) $(SELF_LIBRARY) $(DEP_LIBS)

# corpus.py runs answers in one process for each processor and refuses the result unless every case is answered once.
CORPUS_LAY = LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -B tools/corpus/corpus.py answer
CORPUS_ANSWER = $(CORPUS_LAY) $(CORPUS_ANSWERS) tools/fonts/FONTS $(FONTS_DIR)

# The documents captured from web-platform-tests (tools/corpus/capture.py) are laid out by the same program.
check-corpus: $(CORPUS_ANSWERS) check-fonts check-math-fonts ## Check the recorded corpus and the captured pages, prove the checks fail on planted defects, and score layout's answers
	@rm -rf $(BUILD_DIR)/corpus-images && python3 tools/corpus/images.py $(BUILD_DIR)/corpus-images
	@$(CORPUS_ANSWER) $(BUILD_DIR)/corpus-images $(BUILD_DIR)/corpus-answers.jsonl
	@python3 tools/corpus/corpus.py check --answers $(BUILD_DIR)/corpus-answers.jsonl
	@$(CORPUS_LAY) --ratio=1.5 $(CORPUS_ANSWERS) tools/fonts/FONTS $(FONTS_DIR) $(BUILD_DIR)/corpus-images $(BUILD_DIR)/corpus-answers-1.5.jsonl
	@python3 -B tools/corpus/ratio.py check $(BUILD_DIR)/corpus-answers-1.5.jsonl
	@python3 -B tools/corpus/capture.py check
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -B tools/corpus/capture.py score $(CORPUS_ANSWERS) tools/fonts/FONTS $(FONTS_DIR) $(BUILD_DIR)/corpus-images

# For work on a few cases: CASES holds shell patterns over case names. It says it is partial, scores only those cases,
# and is no part of `make test`; check-corpus is the gate.
CASES ?=

corpus-cases: $(CORPUS_ANSWERS) check-fonts ## Score only the corpus cases CASES names (CASES='grid-* flex-wrap-1'); not the gate
	@if [ -z '$(CASES)' ]; then echo "corpus-cases: give CASES='name-or-pattern ...'; check-corpus runs every case" >&2; exit 1; fi
	@rm -rf $(BUILD_DIR)/corpus-images-partial && python3 tools/corpus/images.py $(BUILD_DIR)/corpus-images-partial
	@set -f; $(CORPUS_ANSWER) $(BUILD_DIR)/corpus-images-partial $(BUILD_DIR)/corpus-answers-partial.jsonl $(CASES)
	@python3 -B tools/corpus/corpus.py partial $(BUILD_DIR)/corpus-answers-partial.jsonl

# The web-platform-tests pages that carry their own expectations (check-layout-th.js), laid out by the corpus's
# answers program and judged by tools/wpt/checklayout.py. The runner's self-test lays pages of its own out, so it
# needs no checkout; `wpt-layout-score` does (tools/wpt/fetch.sh), and reports a score with no threshold.
WPT_ROOT ?= third_party/wpt

check-layout-runner: $(CORPUS_ANSWERS) check-fonts ## Prove the checkLayout runner fails on planted wrong values
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -B tools/wpt/checklayout.py selftest --answers $(CORPUS_ANSWERS) --fonts $(FONTS_DIR)

# WPT_PAGES, when set, limits a run to those pages or directories (paths under WPT_ROOT). Such a run says that it is
# partial and writes its own results file.
WPT_PAGES ?=

wpt-layout-score: $(CORPUS_ANSWERS) check-fonts ## Score layout on the web-platform-tests checkLayout pages (tools/wpt/fetch.sh first)
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" python3 -B tools/wpt/checklayout.py score --answers $(CORPUS_ANSWERS) --fonts $(FONTS_DIR) \
	  --root $(WPT_ROOT) --out $(BUILD_DIR)/wpt-layout-results$(if $(WPT_PAGES),-partial).tsv $(WPT_PAGES)

# Every section a ruling cites is a section of a pinned text (tools/specs/fetch.sh puts them in third_party/specs/),
# checked after a self-test that plants each kind of bad citation.
check-sections: ## Fail unless every section the corpus's rulings cite resolves in a pinned draft
	@python3 -I tools/specs/sections.py check

check-ledger: $(PIN_DUMP) ## Fail if the property ledger misses a pin property or is out of date, or a refusal has no listed owner
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" tools/ledger/check-ledger.sh $(PIN_DUMP)
	@python3 -I tools/ledger/check-refusals.py selftest
	@python3 -I tools/ledger/check-refusals.py check

.PHONY: clean cloc docs docs-pdf examples coverage check-symbols check-stamps check-aliasing check-unit-ops check-percent check-scale check-styles check-fp-contract check-edges check-libm check-no-x87 check-gates check-ledger check-corpus corpus-cases check-layout-runner wpt-layout-score check-sections check-fonts check-math-fonts check-cldr check-math-operators check-work ledger
.PHONY: libver-gen
.PHONY: all install test test-quiet test-asan test-tsan test-valgrind test-valgrind-quiet test-watch uninstall watch check-sanitizer-build
.PHONY: all-debug install-debug test-debug test-valgrind-debug test-watch-debug uninstall-debug watch-debug

watch: ## Watch sources and rebuild
	@while true; do \
		make --no-print-directory all; \
		inotifywait -qr -e modify -e create -e delete -e move src include tests Makefile; \
		done

test-watch: ## Watch sources and rerun the tests
	@while true; do \
		make --no-print-directory test; \
		inotifywait -qr -e modify -e create -e delete -e move src include tests Makefile; \
		done

examples: $(APP_DIR)/$(TARGET) $(EXAMPLES) ## Build the examples

# The dependencies' library directories, from the -L words pkg-config gave, so
# a test run finds them when they are installed in a prefix of their own.
EMPTY :=
SPACE := $(EMPTY) $(EMPTY)
DEP_LIB_DIRS := $(subst $(SPACE),:,$(strip $(patsubst -L%,%,$(filter -L%,$(DEP_LIBS)))))
TEST_LD_PATH := $(APP_DIR):$(LIB_INSTALL_PATH)/$(SUITE)$(if $(DEP_LIB_DIRS),:$(DEP_LIB_DIRS))

check-aliasing: ## Fail if -Wstrict-aliasing is not armed at level 1
	@mkdir -p $(BUILD_DIR)
	@printf 'int glay_alias_probe(float * f);\nint glay_alias_probe(float * f) { int * i = (int *)f; *i = 7; return *i; }\n' > $(BUILD_DIR)/alias_probe.c
	@printf 'int glay_alias_clean(int * i);\nint glay_alias_clean(int * i) { *i = 7; return *i; }\n' > $(BUILD_DIR)/alias_clean.c
	@probe=$$($(CC) $(CFLAGS) -Wno-error -c $(BUILD_DIR)/alias_probe.c -o $(BUILD_DIR)/alias_probe.o 2>&1); \
	ctl=$$($(CC) $(CFLAGS) -Wno-error -c $(BUILD_DIR)/alias_clean.c -o $(BUILD_DIR)/alias_clean.o 2>&1); ctlrc=$$?; \
	if [ $$ctlrc -ne 0 ]; then \
		printf 'check-aliasing: the control file did not compile, so this gate is measuring nothing:\n%s\n' "$$ctl" >&2; \
		exit 1; \
	fi; \
	if printf '%s' "$$ctl" | grep -q 'strict-aliasing'; then \
		printf 'check-aliasing: the control file drew a strict-aliasing diagnostic, so the probe proves nothing:\n%s\n' "$$ctl" >&2; \
		exit 1; \
	fi; \
	if printf '%s' "$$probe" | grep -q 'strict-aliasing'; then \
		printf 'check-aliasing: the planted violation is reported\n'; \
		exit 0; \
	fi; \
	qout=$$($(CC) -Q --help=warnings $(CFLAGS) 2>/dev/null); qrc=$$?; \
	level=$$(printf '%s' "$$qout" | awk '/-Wstrict-aliasing=</{print $$2}'); \
	if [ $$qrc -ne 0 ] || [ -z "$$level" ]; then \
		printf 'check-aliasing: no diagnostic, and %s reports no -Wstrict-aliasing level. That is a compiler which accepts the option and implements nothing.\n' "$(CC)" >&2; \
	elif [ "$$level" = 1 ]; then \
		printf 'check-aliasing: level 1 is set and the planted store still drew no diagnostic.\n' >&2; \
	else \
		printf 'check-aliasing: CFLAGS resolves to -Wstrict-aliasing=%s; only level 1 reports this probe.\n' "$$level" >&2; \
	fi; \
	exit 1

check-unit-ops: ## Fail if a length is read or built outside unit.h
	@tools/check-unit-ops.sh

check-scale: ## Fail if a style's zoom or a written 64 is used beside its one accessor
	@tools/check-scale.sh

check-styles: ## Fail if box generation or layout asks the styled tree for a style beside glay__gen_style()
	@tools/check-styles.sh

check-percent: ## Fail if a percentage is resolved outside markup (p / 100, * 0.01, number_lo)
	@tools/check-percent.sh

check-edges: $(APP_DIR)/$(TARGET) ## Fail on an #include or NEEDED edge outside EDGES_ALLOWED
	@tools/check-edges.sh --allowed '$(EDGES_ALLOWED)' --self $(PROJECT) --includes .
	@tools/check-edges.sh --allowed '$(EDGES_ALLOWED)' --self $(PROJECT) --links $(APP_DIR)

check-gates: ## Prove each gate fails on its planted violation and passes its control
	@CC='$(CC)' GATE_PROJECT='$(PROJECT)' GATE_ALLOWED='$(EDGES_ALLOWED)' GATE_LIBM_EXEMPT='$(LIBM_EXEMPT)' tools/check-gates.sh

check-fp-contract: ## Fail if a compile-flag set lacks -ffp-contract=off (a fused multiply-add changes bits)
	@tools/check-fp-contract.sh

.PHONY: check-arch-flags print-arch-fp-flags
print-arch-fp-flags:
	@echo '$(ARCH_FP_FLAGS)'

check-arch-flags: ## Fail unless the SSE flags follow the compiler's target, not the build machine
	@CC='$(CC)' EXTRA_CFLAGS='$(EXTRA_CFLAGS)' MAKE='$(MAKE_COMMAND)' tools/check-arch-flags.sh

check-libm: $(APP_DIR)/$(TARGET) $(APP_DIR)/$(STATIC_TARGET) ## Fail if any libm function is referenced or defined
	@tools/check-libm.sh $(APP_DIR)/$(TARGET) $(APP_DIR)/$(STATIC_TARGET)

check-no-x87: $(APP_DIR)/$(STATIC_TARGET) ## Fail if an x86 object holds an x87 instruction
	@tools/check-no-x87.sh $(APP_DIR)/$(STATIC_TARGET)

check-stamps: ## Fail if a compile rule names no flags stamp, or a stamp omits a variable
	@python3 tools/check-stamps.py

####################################################################
# Symbols
####################################################################

check-symbols: $(APP_DIR)/$(TARGET) ## Fail if any exported symbol lacks the version namespace
ifeq ($(OS_NAME), Linux)
	@leaked=$$(nm -D --defined-only $(APP_DIR)/$(TARGET) \
		| awk '$$2 ~ /^[TDBR]$$/ {print $$3}' \
		| grep -v '^$(LIBVER_SYMBOL)_' | grep -v '^_' || true); \
	if [ -n "$$leaked" ]; then \
		printf '### Exported symbols missing the $(LIBVER_SYMBOL)_ namespace ###\n%s\n' "$$leaked" >&2; \
		exit 1; \
	fi
	@unexported=$$(find include -name '*.h' -exec awk '/^#if DOXYGEN/{d=1} d==0 && /^[a-z_][A-Za-z0-9_ ]*\**[[:space:]]*glay_[a-z0-9_]+[[:space:]]*\(/{print FILENAME": "$$0} /^#endif/{d=0}' {} + \
		| grep -vE 'typedef|static inline' || true); \
	if [ -n "$$unexported" ]; then \
		printf '### Public declarations without GLAY_API ###\n%s\n' "$$unexported" >&2; \
		exit 1; \
	fi
	@split=$$(nm -D --undefined-only $(APP_DIR)/$(TARGET) \
		| awk '{print $$2}' | grep '^$(LIBVER_SYMBOL)_' || true); \
	if [ -n "$$split" ]; then \
		printf '### Renamed but undefined - a split symbol ###\n%s\n' "$$split" >&2; \
		exit 1; \
	fi
	@nomacros=$$(find include src -name '*.h' \
		! -name 'libver.h' ! -name 'libver_gen.h' ! -name 'namespace.h' ! -name 'macros.h' \
		-exec grep -L '#include <ghoti.io/$(PROJECT)/macros.h>' {} + || true); \
	if [ -n "$$nomacros" ]; then \
		printf '### Headers that do not include macros.h ###\n%s\n' "$$nomacros" >&2; \
		exit 1; \
	fi
	@badguards=$$(find include src -name '*.h' -exec awk 'FNR==1{d=0} !d && /^#ifndef/{print $$2; d=1}' {} + \
		| awk '$$1 !~ /^GHOTI_IO_GLAY_/ {print $$1}' || true); \
	if [ -n "$$badguards" ]; then \
		printf '### Include guards with the wrong prefix ###\n%s\n' "$$badguards" >&2; \
		exit 1; \
	fi
	@dupguards=$$(find include src -name '*.h' -exec awk 'FNR==1{d=0} !d && /^#ifndef/{print $$2; d=1}' {} + \
		| sort | uniq -d || true); \
	if [ -n "$$dupguards" ]; then \
		printf '### Headers sharing an include guard ###\n%s\n' "$$dupguards" >&2; \
		exit 1; \
	fi
	@printf 'Every exported symbol carries the %s_ namespace.\n' "$(LIBVER_SYMBOL)"
else
	@printf 'check-symbols: skipped (Linux only)\n'
endif

# Each test program is a target of its own, so `make -j` runs several at once, and the slowest are cut into gtest
# shards, which between them run every one of its tests once. Without -j the programs run one after another.
TEST_SHARDS_testDepth := 0 1 2 3 4 5
TEST_SHARDS_testEdits := 0 1 2 3
TEST_SHARDS_testIncremental := 0 1 2 3
TEST_SHARDS_testOom := 0 1 2

shards_of = $(or $(TEST_SHARDS_$1),0)

# $1 the program, $2 the shard
define test-run-rule
TEST_RUNS += run~$1~$2
run~$1~$2: $(APP_DIR)/$1$(EXE_EXTENSION) | check-fonts
	@out=$$$$(GTEST_TOTAL_SHARDS=$(words $(call shards_of,$1)) GTEST_SHARD_INDEX=$2 LD_LIBRARY_PATH="$$(TEST_LD_PATH)" \
		$$< --gtest_brief=1 2>&1); rc=$$$$?; \
	printf '\n### Running %s (part %s of %s) ###\n\n%s\n' $1 $$$$(($2 + 1)) $(words $(call shards_of,$1)) "$$$$out"; exit $$$$rc
endef

TEST_RUNS :=
$(foreach t,$(TEST_NAMES),$(foreach i,$(call shards_of,$t),$(eval $(call test-run-rule,$t,$i))))
.PHONY: $(TEST_RUNS)

test: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) $(TEST_GATES) $(TEST_RUNS) ## Build and run the tests (make -j runs in parallel)

test-quiet: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) check-fonts ## Run tests, one line per suite
	@total_tests=0; total_passed=0; total_failed=0; total_time=0; failed_suites=""; any_failed=0; \
	printf '\n%-30s %8s %10s %s\n' "Test Suite" "Tests" "Time" "Status"; \
	for test_exe in $(TEST_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		output=$$(LD_LIBRARY_PATH="$(TEST_LD_PATH)" $$test_exe --gtest_brief=1 2>&1); \
		exit_code=$$?; \
		num_tests=$$(echo "$$output" | grep -oP '\[\s*=+\s*\]\s*\K\d+(?=\s+tests?)' | head -1); \
		time_ms=$$(echo "$$output" | grep -oP '\(\K\d+(?=\s*ms\s*total\))' | head -1); \
		[ -z "$$num_tests" ] && num_tests=0; \
		[ -z "$$time_ms" ] && time_ms=0; \
		total_tests=$$((total_tests + num_tests)); \
		total_time=$$((total_time + time_ms)); \
		if [ $$exit_code -eq 0 ]; then \
			total_passed=$$((total_passed + num_tests)); \
			printf '%-30s %8d %8dms PASS\n' "$$test_name" "$$num_tests" "$$time_ms"; \
		else \
			any_failed=1; \
			failures=$$(echo "$$output" | grep -oP '\[\s*FAILED\s*\]\s*\K\d+' | head -1); \
			[ -z "$$failures" ] && failures=$$num_tests; \
			[ "$$failures" -eq 0 ] && failures=1; \
			total_failed=$$((total_failed + failures)); \
			total_passed=$$((total_passed + num_tests - failures)); \
			printf '%-30s %8d %8dms FAIL (exit %d)\n' "$$test_name" "$$num_tests" "$$time_ms" "$$exit_code"; \
			failed_suites="$$failed_suites\n=== $$test_name FAILURES ===\n$$output\n"; \
		fi; \
	done; \
	if [ $$any_failed -eq 0 ]; then \
		printf '%-30s %8d %6dms PASS\n\n' "TOTAL" "$$total_tests" "$$total_time"; \
	else \
		printf '%-30s %8d %6dms FAIL (%d failed)\n' "TOTAL" "$$total_tests" "$$total_time" "$$total_failed"; \
		printf '%s\n' "$$failed_suites"; \
		exit 1; \
	fi

# testDepth is left out of Valgrind: it measures the stack a layout takes, each test in a forked child that exits with
# the parent's heap still allocated, which Valgrind gives as that child's leak and as its exit status. The plain and
# sanitizer builds run it.
VALGRIND_EXECUTABLES := $(filter-out %/testDepth$(EXE_EXTENSION),$(TEST_EXECUTABLES))

test-valgrind: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) check-fonts ## Run the tests under Valgrind
ifeq ($(OS_NAME), Linux)
	@for test_exe in $(VALGRIND_EXECUTABLES); do \
		printf '\n### Valgrind %s ###\n\n' "$$(basename $$test_exe)"; \
		LD_LIBRARY_PATH="$(TEST_LD_PATH)" valgrind $(VALGRIND_FLAGS) $$test_exe --gtest_brief=1 || exit 1; \
	done
else
	@printf 'Valgrind is only available on Linux\n' >&2; exit 1
endif

test-valgrind-quiet: $(APP_DIR)/$(TARGET) $(TEST_EXECUTABLES) ## Valgrind, one line per suite
ifeq ($(OS_NAME), Linux)
	@total_tests=0; total_failed=0; total_time=0; failed_suites=""; \
	printf '\n%-30s %8s %10s %s\n' "Test Suite (Valgrind)" "Tests" "Time" "Status"; \
	for test_exe in $(VALGRIND_EXECUTABLES); do \
		test_name=$$(basename $$test_exe $(EXE_EXTENSION)); \
		output=$$(LD_LIBRARY_PATH="$(TEST_LD_PATH)" valgrind $(VALGRIND_FLAGS) $$test_exe --gtest_brief=1 2>&1); \
		exit_code=$$?; \
		num_tests=$$(echo "$$output" | grep -oP '\[\s*=+\s*\]\s*\K\d+(?=\s+tests?)' | head -1); \
		time_ms=$$(echo "$$output" | grep -oP '\(\K\d+(?=\s*ms\s*total\))' | head -1); \
		[ -z "$$num_tests" ] && num_tests=0; \
		[ -z "$$time_ms" ] && time_ms=0; \
		total_tests=$$((total_tests + num_tests)); \
		total_time=$$((total_time + time_ms)); \
		has_leak=$$(echo "$$output" | grep -c "are definitely lost\|are indirectly lost\|are possibly lost" || true); \
		if [ $$exit_code -eq 0 ] && [ $$has_leak -eq 0 ]; then \
			printf '%-30s %8d %8dms PASS\n' "$$test_name" "$$num_tests" "$$time_ms"; \
		else \
			total_failed=$$((total_failed + 1)); \
			printf '%-30s %8d %8dms FAIL\n' "$$test_name" "$$num_tests" "$$time_ms"; \
			failed_suites="$$failed_suites\n=== $$test_name ===\n$$output\n"; \
		fi; \
	done; \
	if [ $$total_failed -eq 0 ]; then \
		printf '%-30s %8d %6dms PASS\n\n' "TOTAL" "$$total_tests" "$$total_time"; \
	else \
		printf '%-30s %8d %6dms FAIL (%d suites)\n' "TOTAL" "$$total_tests" "$$total_time" "$$total_failed"; \
		printf '%s\n' "$$failed_suites"; \
		exit 1; \
	fi
else
	@printf 'Valgrind is only available on Linux\n' >&2; exit 1
endif

####################################################################
# Counted work: the library with a count of its basic blocks, in a tree of its own
####################################################################

# A pass that is quadratic in the depth of a page is to fail a test on any machine, and no test may ask a clock, which
# answers for whatever else runs. So the programs that compare the work of a page with that of one some times its size
# are linked once more, to a library that calls __sanitizer_cov_trace_pc (tests/test_helpers.cpp) at every basic block,
# and the tests in WORK_FILTER run there. In the ordinary programs the same tests count layouts and measures. A
# paragraph's work is mostly layout-inline's, which installs an archive that counts in the same way (the `work_library`
# of its .pc file); its functions are taken from there, ahead of the shared library's.
WORK_FLAGS := -fsanitize-coverage=trace-pc
WORK_TESTS := testDepth testInline testMath_boxes testMath_operators testMath_schemata testMath_script_boxes
WORK_FILTER := *.WorkGrows*:MathOperators.AnOperatorIsStretchedTwiceAtMost:MathScriptBoxes.ABoxIsLaidOutTwiceAtMostAtAnyDepth
WORK_BUILD_DIR := ./build/$(BUILD)-work
WORK_OBJ_DIR := $(WORK_BUILD_DIR)/objects
WORK_FLAGS_STAMP := $(WORK_OBJ_DIR)/.flags
WORK_APP_DIR := $(WORK_BUILD_DIR)/apps
WORK_LIBOBJECTS := $(patsubst src/%.c,$(WORK_OBJ_DIR)/%.o,$(SOURCES))
-include $(WORK_LIBOBJECTS:.o=.d)
WORK_ARCHIVE := $(WORK_APP_DIR)/$(STATIC_TARGET)
WORK_INLINE := $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_LOOKUP_PATH) pkg-config --variable=work_library ghoti.io-layout-inline$(BRANCH) 2>/dev/null)
WORK_SELF_LIBRARY := -Wl,--whole-archive $(WORK_ARCHIVE) -Wl,--no-whole-archive $(WORK_INLINE) $(DEP_LIBS)
WORK_EXECUTABLES := $(addprefix $(WORK_APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(WORK_TESTS)))

$(WORK_OBJ_DIR)/%.o: src/%.c $(WORK_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(LIB_CFLAGS) $(WORK_FLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(WORK_ARCHIVE): $(WORK_LIBOBJECTS)
	@mkdir -p $(@D)
	@rm -f $@
	ar rcs $@ $^

define work-executable-rule
$(WORK_APP_DIR)/$2$(EXE_EXTENSION): $(OBJ_DIR)/tests/$(basename $(notdir $1)).o $(TEST_HELPER_OBJ) $(WORK_ARCHIVE) $(WORK_INLINE) | work-inline
	@mkdir -p $$(@D)
	$(CXX) $(CXXFLAGS) -o $$@ $(OBJ_DIR)/tests/$(basename $(notdir $1)).o $(TEST_HELPER_OBJ) $(LDFLAGS) $(TEST_LDFLAGS) $(WORK_SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),$(if $(filter $(WORK_TESTS),$(word 2,$(subst |, ,$(pair)))),\
	$(eval $(call work-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair)))))))

.PHONY: work-inline
work-inline:
	@[ -n "$(WORK_INLINE)" ] && [ -f "$(WORK_INLINE)" ] || { echo "check-work: ghoti.io-layout-inline$(BRANCH) names no counting archive (work_library): install a current layout-inline" >&2; exit 1; }

check-work: $(WORK_EXECUTABLES) check-fonts ## Fail if the work of a page grows faster than the page
	@for t in $(WORK_EXECUTABLES); do \
		out=$$(GLAY_TEST_WORK=1 LD_LIBRARY_PATH="$(TEST_LD_PATH)" $$t --gtest_brief=1 --gtest_filter='$(WORK_FILTER)' 2>&1); rc=$$?; \
		printf '%s\n' "$$out"; [ $$rc -eq 0 ] || exit $$rc; \
		case "$$out" in *'1 test from 1 test suite ran'*) ;; *) echo "check-work: $$t has not one test of work: is it renamed?" >&2; exit 1 ;; esac; \
	done

$(WORK_FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(LIB_CFLAGS) $(WORK_FLAGS) $(CXXFLAGS) $(LDFLAGS) $(INCLUDE) $(WORK_SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS) $(TEST_LDFLAGS)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

####################################################################
# ASan + UBSan, in their own tree
####################################################################

UBSAN_CHECKS := undefined,float-cast-overflow
ASAN_UBSAN_FLAGS := -fsanitize=address,$(UBSAN_CHECKS) -fno-sanitize-recover=$(UBSAN_CHECKS) -fno-omit-frame-pointer -g -O1
COV_BUILD_DIR := ./build/$(BUILD)-cov
ASAN_BUILD_DIR := ./build/$(BUILD)-asan
ASAN_OBJ_DIR := $(ASAN_BUILD_DIR)/objects
ASAN_FLAGS_STAMP := $(ASAN_OBJ_DIR)/.flags
ASAN_APP_DIR := $(ASAN_BUILD_DIR)/apps
ASAN_LIBOBJECTS := $(patsubst src/%.c,$(ASAN_OBJ_DIR)/%.o,$(SOURCES))
ASAN_DEPFILES := $(ASAN_LIBOBJECTS:.o=.d) \
	$(foreach pair,$(TEST_PAIRS),$(ASAN_OBJ_DIR)/tests/$(basename $(notdir $(word 1,$(subst |, ,$(pair))))).d) \
	$(patsubst tests/%.cpp,$(ASAN_OBJ_DIR)/tests/%.d,$(TEST_HELPER_SRC))
-include $(ASAN_DEPFILES)
ASAN_ARCHIVE := $(ASAN_APP_DIR)/$(STATIC_TARGET)
ASAN_SELF_LIBRARY := -Wl,--whole-archive $(ASAN_ARCHIVE) -Wl,--no-whole-archive $(DEP_LIBS)
ASAN_CFLAGS := $(CFLAGS) $(ASAN_UBSAN_FLAGS) -DGLAY_BUILD
ASAN_CXXFLAGS := $(CXXFLAGS) $(ASAN_UBSAN_FLAGS)
ASAN_LDFLAGS := $(LDFLAGS) $(ASAN_UBSAN_FLAGS)
ifeq ($(UNAME_S), Linux)
	ASAN_CFLAGS += -fPIC
endif

$(ASAN_OBJ_DIR)/%.o: src/%.c $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(ASAN_CFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(ASAN_ARCHIVE): $(ASAN_LIBOBJECTS)
	@mkdir -p $(@D)
	@rm -f $@
	ar rcs $@ $^

$(ASAN_OBJ_DIR)/tests/%.o: tests/%.cpp $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(ASAN_CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(ASAN_OBJ_DIR)/tests/%.o: tests/unit/%.cpp $(ASAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(ASAN_CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

ASAN_TEST_HELPER_OBJ := $(patsubst tests/%.cpp,$(ASAN_OBJ_DIR)/tests/%.o,$(TEST_HELPER_SRC))

define asan-test-executable-rule
ASAN_TEST_OBJ_$1 := $(ASAN_OBJ_DIR)/tests/$(basename $(notdir $1)).o

$(ASAN_APP_DIR)/$2$(EXE_EXTENSION): $$(ASAN_TEST_OBJ_$1) $(ASAN_TEST_HELPER_OBJ) $(ASAN_ARCHIVE)
	@mkdir -p $$(@D)
	$(CXX) $(ASAN_CXXFLAGS) -o $$@ $$(ASAN_TEST_OBJ_$1) $(ASAN_TEST_HELPER_OBJ) $(ASAN_LDFLAGS) $(ASAN_SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),\
	$(eval $(call asan-test-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair))))))

ASAN_TEST_EXECUTABLES := $(addprefix $(ASAN_APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(TEST_NAMES)))
ASAN_RUNTIME := $(shell $(CC) -print-file-name=libasan.so 2>/dev/null)

####################################################################
# ThreadSanitizer, in its own tree
####################################################################

# cutil's atomics are functions of cutil, and the sanitizer sees an atomic only
# in code it instrumented: run this against a prefix whose cutil (at least) was
# built with EXTRA_CFLAGS=-fsanitize=thread EXTRA_LDFLAGS=-fsanitize=thread,
# or the hand-off of a result's last reference is reported as a race.
TSAN_FLAGS := -fsanitize=thread -fno-omit-frame-pointer -g -O1
TSAN_BUILD_DIR := ./build/$(BUILD)-tsan
TSAN_OBJ_DIR := $(TSAN_BUILD_DIR)/objects
TSAN_FLAGS_STAMP := $(TSAN_OBJ_DIR)/.flags
TSAN_APP_DIR := $(TSAN_BUILD_DIR)/apps
TSAN_LIBOBJECTS := $(patsubst src/%.c,$(TSAN_OBJ_DIR)/%.o,$(SOURCES))
TSAN_DEPFILES := $(TSAN_LIBOBJECTS:.o=.d) \
	$(foreach pair,$(TEST_PAIRS),$(TSAN_OBJ_DIR)/tests/$(basename $(notdir $(word 1,$(subst |, ,$(pair))))).d) \
	$(patsubst tests/%.cpp,$(TSAN_OBJ_DIR)/tests/%.d,$(TEST_HELPER_SRC))
-include $(TSAN_DEPFILES)
TSAN_CFLAGS := $(CFLAGS) $(TSAN_FLAGS) -DGLAY_BUILD
TSAN_CXXFLAGS := $(CXXFLAGS) $(TSAN_FLAGS)
TSAN_LDFLAGS := $(LDFLAGS) $(TSAN_FLAGS)
ifeq ($(UNAME_S), Linux)
	TSAN_CFLAGS += -fPIC
endif

$(TSAN_OBJ_DIR)/%.o: src/%.c $(TSAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CC) $(TSAN_CFLAGS) $(INCLUDE) -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(TSAN_OBJ_DIR)/tests/%.o: tests/%.cpp $(TSAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(TSAN_CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

$(TSAN_OBJ_DIR)/tests/%.o: tests/unit/%.cpp $(TSAN_FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	$(CXX) $(TSAN_CXXFLAGS) $(INCLUDE) -Itests -c $< -MMD -MP -MF $(@:.o=.d) -o $@

TSAN_TEST_HELPER_OBJ := $(patsubst tests/%.cpp,$(TSAN_OBJ_DIR)/tests/%.o,$(TEST_HELPER_SRC))

# The library's objects are linked into each program directly: every one of them, as the other trees' whole archive does.
define tsan-test-executable-rule
TSAN_TEST_OBJ_$1 := $(TSAN_OBJ_DIR)/tests/$(basename $(notdir $1)).o

$(TSAN_APP_DIR)/$2$(EXE_EXTENSION): $$(TSAN_TEST_OBJ_$1) $(TSAN_TEST_HELPER_OBJ) $(TSAN_LIBOBJECTS)
	@mkdir -p $$(@D)
	$(CXX) $(TSAN_CXXFLAGS) -o $$@ $$(TSAN_TEST_OBJ_$1) $(TSAN_TEST_HELPER_OBJ) $(TSAN_LIBOBJECTS) $(TSAN_LDFLAGS) $(DEP_LIBS) $(TESTFLAGS)
endef

$(foreach pair,$(TEST_PAIRS),\
	$(eval $(call tsan-test-executable-rule,$(word 1,$(subst |, ,$(pair))),$(word 2,$(subst |, ,$(pair))))))

TSAN_TEST_EXECUTABLES := $(addprefix $(TSAN_APP_DIR)/,$(addsuffix $(EXE_EXTENSION),$(TEST_NAMES)))

test-tsan: $(TSAN_TEST_EXECUTABLES) check-fonts ## Build with ThreadSanitizer and run the tests
	@for test_exe in $(TSAN_TEST_EXECUTABLES); do \
		printf '\n### TSan %s ###\n\n' "$$(basename $$test_exe)"; \
		LD_PRELOAD= LD_LIBRARY_PATH="$(LIB_INSTALL_PATH)/$(SUITE)$(if $(DEP_LIB_DIRS),:$(DEP_LIB_DIRS))" \
			TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:allocator_may_return_null=1 \
			$$test_exe --gtest_brief=1 || exit 1; \
	done
	@printf '\nThreadSanitizer suite clean.\n'

$(TSAN_FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(TSAN_CFLAGS) $(TSAN_CXXFLAGS) $(TSAN_LDFLAGS) $(INCLUDE) $(DEP_LIBS) $(TESTFLAGS)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

test-asan: $(ASAN_TEST_EXECUTABLES) check-fonts ## Build with ASan+UBSan and run the tests
	@for test_exe in $(ASAN_TEST_EXECUTABLES); do \
		printf '\n### ASan+UBSan %s ###\n\n' "$$(basename $$test_exe)"; \
		LD_PRELOAD="$(ASAN_RUNTIME)$${LD_PRELOAD:+:$$LD_PRELOAD}" \
		LD_LIBRARY_PATH="$(ASAN_APP_DIR):$(LIB_INSTALL_PATH)/$(SUITE)$(if $(DEP_LIB_DIRS),:$(DEP_LIB_DIRS))" \
			$$test_exe --gtest_brief=1 || exit 1; \
	done
	@printf '\nASan+UBSan suite clean.\n'

# The ASan tree is built with its own flags (-O1 and the instrumentation), and
# with -Werror a warning that only those flags raise fails test-asan while
# `make test` passes; that goes unseen until someone runs test-asan, because
# nothing else builds the tree. So `make test` builds every ASan+UBSan test
# program, library objects and test objects and the link, without running
# them: running is test-asan's job. Linux only, where the sanitizer is part of
# the toolchain.
check-sanitizer-build: ## Fail if the ASan+UBSan test programs stop building
ifeq ($(OS_NAME), Linux)
check-sanitizer-build: $(ASAN_TEST_EXECUTABLES)
	@printf 'The ASan+UBSan test programs build.\n'
else
	@printf 'check-sanitizer-build: skipped (Linux only)\n'
endif

####################################################################
# Install
####################################################################

LDCONF_INSTALL_PATH ?= /etc/ld.so.conf.d
PC_REQUIRES := $(DEP_PCS)
PKGCONFIG_INSTALL_PATH ?= $(PC_INSTALL_PATH)

# The license texts and third-party notices, installed with the library.
INSTALL_DOCS := COPYING COPYING.LESSER THIRD_PARTY_NOTICES.md
DOC_INSTALL_PATH ?= $(patsubst %/include,%/share,$(INCLUDE_INSTALL_PATH))/doc/$(SUITE)/$(PROJECT)$(BRANCH)

check-install-docs: ## Fail if install would leave a license or notice file behind
	@missing="$(filter-out $(INSTALL_DOCS),$(wildcard COPYING* NOTICE* THIRD_PARTY*))"; \
	if [ -n "$$missing" ]; then echo "check-install-docs: not in INSTALL_DOCS: $$missing"; exit 1; fi
	@$(MAKE) --no-print-directory -n -o all install | grep -F 'cp $(INSTALL_DOCS) $(DOC_INSTALL_PATH)/' >/dev/null || \
		{ echo "check-install-docs: install does not copy $(INSTALL_DOCS)"; exit 1; }

test: check-install-docs
.PHONY: check-install-docs

install: all ## Install the library
	@mkdir -p $(LIB_INSTALL_PATH)/$(SUITE)
ifeq ($(OS_NAME), Linux)
	@cp $(APP_DIR)/$(TARGET) $(LIB_INSTALL_PATH)/$(SUITE)/
	@ln -f -s $(TARGET) $(LIB_INSTALL_PATH)/$(SUITE)/$(SO_NAME)
	@ln -f -s $(SO_NAME) $(LIB_INSTALL_PATH)/$(SUITE)/$(BASE_NAME)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then mkdir -p $(LDCONF_INSTALL_PATH); fi
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then echo "$(LIB_INSTALL_PATH)/$(SUITE)" > $(LDCONF_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).conf; fi
endif
ifeq ($(OS_NAME), Windows)
	@mkdir -p $(BIN_INSTALL_PATH) $(LIB_INSTALL_PATH)/$(SUITE)
	@cp $(APP_DIR)/$(TARGET).a $(LIB_INSTALL_PATH)/$(SUITE)/
	@cp $(APP_DIR)/$(TARGET) $(BIN_INSTALL_PATH)/
endif
	@rm -rf $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@mkdir -p $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@if [ -d include/ghoti.io ]; then \
		cp -r include/ghoti.io $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)/ ; \
	fi
	@if [ -d $(GEN_DIR)/ghoti.io ]; then \
		cp -r $(GEN_DIR)/ghoti.io $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)/ ; \
	fi
	@mkdir -p $(PKGCONFIG_INSTALL_PATH)
	@cat pkgconfig/$(SUITE)-$(PROJECT).pc | sed 's/(SUITE)/$(SUITE)/g; s/(PROJECT)/$(PROJECT)/g; s/(BRANCH)/$(BRANCH)/g; s/(VERSION)/$(VERSION)/g; s|(PC_LIB_DIR)|$(PC_LIB_DIR)|g; s|(PC_INCLUDE_DIR)|$(PC_INCLUDE_DIR)|g; s|(REQUIRES)|$(PC_REQUIRES)|g' > $(PKGCONFIG_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).pc
	@mkdir -p $(DOC_INSTALL_PATH)
	@cp $(INSTALL_DOCS) $(DOC_INSTALL_PATH)/
ifeq ($(OS_NAME), Linux)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then ldconfig >> /dev/null 2>&1; fi
endif
	@echo "Ghoti.io $(PROJECT)$(BRANCH) installed"

uninstall: ## Delete the installed files
	@rm -rf $(DOC_INSTALL_PATH)
ifeq ($(OS_NAME), Linux)
	@rm -f $(LIB_INSTALL_PATH)/$(SUITE)/$(BASE_NAME)*
	@rm -f $(LDCONF_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).conf
endif
ifeq ($(OS_NAME), Windows)
	@rm -f $(LIB_INSTALL_PATH)/$(SUITE)/$(TARGET).a
	@rm -f $(BIN_INSTALL_PATH)/$(TARGET)
endif
	@rm -rf $(INCLUDE_INSTALL_PATH)/$(SUITE)/$(PROJECT)$(BRANCH)
	@rm -f $(PKGCONFIG_INSTALL_PATH)/$(SUITE)-$(PROJECT)$(BRANCH).pc
ifeq ($(OS_NAME), Linux)
	@if [ -n "$(LDCONF_INSTALL_PATH)" ]; then ldconfig >> /dev/null 2>&1; fi
endif
	@echo "Ghoti.io $(PROJECT)$(BRANCH) has been uninstalled"

debug: ## Build in DEBUG mode
	make all BUILD=debug

install-debug: ## Install the DEBUG library
	make install BUILD=debug

uninstall-debug: ## Uninstall the DEBUG library
	make uninstall BUILD=debug

test-debug: ## Run the tests in DEBUG mode
	make test BUILD=debug

test-valgrind-debug: ## Valgrind in DEBUG mode
	make test-valgrind BUILD=debug

watch-debug: ## Watch and rebuild in DEBUG mode
	make watch BUILD=debug

test-watch-debug: ## Watch and test in DEBUG mode
	make test-watch BUILD=debug

docs: ## Generate documentation under docs/
	doxygen

docs-pdf: docs ## Generate the PDF manual
	cd ./docs/latex/ && make
	mv -f ./docs/latex/refman.pdf ./docs/$(SUITE)-$(PROJECT)$(BRANCH)-docs.pdf

cloc: ## Count the lines of code used in the project
	cloc src include tests Makefile

coverage: ## Build instrumented, run the tests, and report line coverage
	@rm -rf $(COV_BUILD_DIR)/objects/*.gcda \
		$(COV_BUILD_DIR)/objects/*/*.gcda 2> /dev/null || true
	@status=0; \
	$(MAKE) --no-print-directory test TEST_GATES= \
		BUILD_DIR=$(COV_BUILD_DIR) \
		EXTRA_CFLAGS="--coverage -O0 -fprofile-update=atomic" \
		EXTRA_LDFLAGS="--coverage" > /dev/null || status=$$?; \
	if [ $$status -eq 0 ]; then \
		tools/coverage.sh $(COV_BUILD_DIR)/objects || status=$$?; \
	else \
		printf 'coverage: the instrumented test run failed; no report\n' >&2; \
	fi; \
	exit $$status

clean: ## Remove the build directories
	-@rm -rf ./build

help: ## Display this help
	@grep -E '^[ a-zA-Z_-]+:.*?## .*$$' Makefile | sort | sed 's/\([^:]*\):.*## \(.*\)/\1:\2/' | awk -F: '{printf "%-22s %s\n", $$1, $$2}'

####################################################################
# Flag stamps. At the end so they are not the default goal, and so the
# directories they name have already been assigned.
####################################################################

####################################################################
# Fuzzing (libFuzzer)
####################################################################
#
# The library is built again with -fsanitize=fuzzer-no-link rather than linked
# as it is: libFuzzer steers its mutations by the coverage it observes, and a
# harness linked against an uninstrumented library sees none of the layout's
# branches.  -w because the fuzz tree is not a warning gate.  The tree is under
# the build directory, which `make clean` empties.
FUZZ_CC ?= clang
FUZZ_CXX ?= clang++
FUZZ_CC_OK := $(shell which $(FUZZ_CC) 2>/dev/null)
FUZZ_SAN := -fsanitize=address,$(UBSAN_CHECKS) -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1 -fstrict-aliasing -ffp-contract=off $(ARCH_FP_FLAGS)
FUZZ_DIR := $(BUILD_DIR)/fuzz
FUZZ_OBJ_DIR := $(FUZZ_DIR)/objects
FUZZ_APP_DIR := $(FUZZ_DIR)/apps
FUZZ_OBJECTS := $(patsubst src/%.c,$(FUZZ_OBJ_DIR)/%.o,$(SOURCES))
FUZZ_CORPUS := tests/fuzz/corpus

# A smoke-test length by default; for a campaign: make fuzz FUZZ_TIME=3600
FUZZ_TIME ?= 60

$(FUZZ_OBJ_DIR)/%.o: src/%.c $(FLAGS_STAMP) | $(LIBVER_GEN)
	@mkdir -p $(@D)
	@$(FUZZ_CC) $(FUZZ_SAN) -fsanitize=fuzzer-no-link -std=c17 -w $(INCLUDE) -c $< -o $@ -MMD -MP -MF $(@:.o=.d)

-include $(FUZZ_OBJECTS:.o=.d)

$(FUZZ_APP_DIR)/fuzz_layout: tests/fuzz/fuzz_layout.cpp $(FUZZ_OBJECTS) $(FLAGS_STAMP)
	@if [ -z "$(FUZZ_CC_OK)" ]; then echo "fuzzing requires $(FUZZ_CXX); install clang or set FUZZ_CC/FUZZ_CXX"; exit 1; fi
	@mkdir -p $(@D)
	@printf "\n### Building fuzz harness: fuzz_layout ###\n"
	$(FUZZ_CXX) $(FUZZ_SAN) -fsanitize=fuzzer -std=c++20 -w $(INCLUDE) -o $@ $< $(FUZZ_OBJECTS) $(DEP_LIBS) -lm

fuzz-layout: ## Build the layout fuzz harness (requires clang)
fuzz-layout: $(FUZZ_APP_DIR)/fuzz_layout

fuzz-run-layout: ## Run the layout fuzzer for $(FUZZ_TIME) seconds
fuzz-run-layout: $(FUZZ_APP_DIR)/fuzz_layout check-fonts
	@mkdir -p $(FUZZ_CORPUS)/layout
	@printf "\n### Fuzzing layout for $(FUZZ_TIME)s ###\n"
	@LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(FUZZ_APP_DIR)/fuzz_layout $(FUZZ_CORPUS)/layout -max_total_time=$(FUZZ_TIME) -print_final_stats=1

fuzz: ## Build and run every fuzzer for $(FUZZ_TIME) seconds
fuzz: fuzz-run-layout

# Every committed seed, replayed in an ordinary build with the build's own compiler: a seed a campaign kept is a
# test, not a campaign to repeat, and needs no clang.  tests/fuzz/replay_main.cpp feeds each file once.  The gate is
# seen to fail first: the replay built with GLAY_REPLAY_PLANT aborts after its first input.
FUZZ_REPLAY_DIR := $(APP_DIR)/fuzz-replay
FUZZ_REPLAY_DEPS := tests/fuzz/fuzz_layout.cpp tests/fuzz/replay_main.cpp $(APP_DIR)/$(STATIC_TARGET) $(FLAGS_STAMP)
FUZZ_REPLAY_BUILD = $(CXX) -std=c++20 -O1 -g -w -ffp-contract=off $(ARCH_FP_FLAGS) -DGLAY_STATIC $(INCLUDE)

$(FUZZ_REPLAY_DIR)/fuzz_layout$(EXE_EXTENSION): $(FUZZ_REPLAY_DEPS)
	@mkdir -p $(@D)
	@$(FUZZ_REPLAY_BUILD) -o $@ $< tests/fuzz/replay_main.cpp $(LDFLAGS) $(SELF_LIBRARY) -lm

$(FUZZ_REPLAY_DIR)/planted$(EXE_EXTENSION): $(FUZZ_REPLAY_DEPS)
	@mkdir -p $(@D)
	@$(FUZZ_REPLAY_BUILD) -DGLAY_REPLAY_PLANT -o $@ $< tests/fuzz/replay_main.cpp $(LDFLAGS) $(SELF_LIBRARY) -lm

fuzz-replay: ## Replay the fuzz harness's committed seeds
fuzz-replay: $(FUZZ_REPLAY_DIR)/fuzz_layout$(EXE_EXTENSION) $(FUZZ_REPLAY_DIR)/planted$(EXE_EXTENSION) check-fonts
	@seeds=$$(ls tests/fuzz/corpus/layout/*.seed 2>/dev/null); \
	if [ -z "$$seeds" ]; then printf 'fuzz-replay: FAIL: there are no committed seeds\n' >&2; exit 1; fi; \
	if LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(FUZZ_REPLAY_DIR)/planted$(EXE_EXTENSION) $$seeds > $(BUILD_DIR)/fuzz-replay.log 2>&1; then \
		printf 'fuzz-replay: FAIL: the planted replay exited 0; this gate cannot see a crash\n' >&2; exit 1; fi; \
	if ! LD_LIBRARY_PATH="$(TEST_LD_PATH)" $(FUZZ_REPLAY_DIR)/fuzz_layout$(EXE_EXTENSION) $$seeds > $(BUILD_DIR)/fuzz-replay.log 2>&1; then \
		printf 'fuzz-replay: FAIL: crashed on %s\n' "$$(grep '^replay: ' $(BUILD_DIR)/fuzz-replay.log | tail -1 | cut -c9-)" >&2; \
		tail -20 $(BUILD_DIR)/fuzz-replay.log >&2; exit 1; fi; \
	printf 'fuzz-replay: %d committed seeds replayed without a crash; the planted replay was seen to fail\n' $$(echo "$$seeds" | wc -l)

check-seeds: ## Fail if a fuzz seed is named so that .gitignore hides it, or the seeds are gone
	@bad=$$(find tests/fuzz/corpus -type f -name 'seed*' 2>/dev/null); \
	if [ -n "$$bad" ]; then printf 'check-seeds: named so that .gitignore hides them (the spelling is <name>.seed):\n'; printf '  %s\n' $$bad; exit 1; fi; \
	n=$$(ls tests/fuzz/corpus/layout/*.seed 2>/dev/null | wc -l); \
	if [ "$$n" -lt 40 ]; then printf 'check-seeds: only %s seed(s), fewer than the 40 the corpus has had\n' "$$n"; exit 1; fi; \
	printf 'check-seeds: %s committed seed(s), none named out of reach\n' "$$n"

.PHONY: fuzz fuzz-layout fuzz-run-layout fuzz-replay check-seeds

.PHONY: force-flags

$(FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(LIB_CFLAGS) $(CFLAGS) $(CXXFLAGS) $(LDFLAGS) $(INCLUDE) $(SELF_LIBRARY) $(DEP_LIBS) $(AS_NEEDED) $(TESTFLAGS) $(TEST_LDFLAGS) $(OS_SPECIFIC_LIBRARY_NAME_FLAG) $(FUZZ_CC) $(FUZZ_CXX) $(FUZZ_SAN)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@

$(ASAN_FLAGS_STAMP): force-flags
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC) $(CXX) $(ASAN_CFLAGS) $(ASAN_CXXFLAGS) $(ASAN_LDFLAGS) $(INCLUDE) $(ASAN_SELF_LIBRARY) $(DEP_LIBS) $(TESTFLAGS)' > $@.new
	@cmp -s $@.new $@ 2>/dev/null && rm -f $@.new || mv -f $@.new $@
