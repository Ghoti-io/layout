#!/bin/sh
#
# Fail if layout code reads or builds a length other than through unit.h.
#
# A length is a GLAY_Unit and every operation that produces one is a function of
# include/ghoti.io/layout/unit.h, which saturates and sets the clamped flag. A source
# file that reads `.raw` or `->raw`, or builds a unit with a brace initializer or a
# compound literal, does arithmetic the rule does not cover: a raw int32 add is the
# defect that undoes the saturation silently. Only unit.h may.
#
# The gate proves itself first, on every run, against fixtures it writes to a
# temporary directory (a clean control, one plant per pattern, and an empty tree) and
# refuses to scan the library unless the control passes, each plant is reported with
# its file and line, and the empty tree fails.
#
# Usage: check-unit-ops.sh [--self-test-only] [dir...]     (default dirs: src include)

set -u

PATTERNS='\.raw([^A-Za-z0-9_]|$)
->raw([^A-Za-z0-9_]|$)
GLAY_Unit[[:space:]]+[A-Za-z_][A-Za-z0-9_]*[[:space:]]*=[[:space:]]*\{
\(GLAY_Unit\)[[:space:]]*\{'

# scan <exempt-basename> <dir>...  -> prints file:line:text for each hit; returns 1 when
# nothing was read (an empty population), 2 when there is a hit, 0 when clean.
scan() {
  exempt=$1
  shift
  files=$(find "$@" -type f \( -name '*.c' -o -name '*.h' -o -name '*.cpp' \) ! -name "$exempt" 2>/dev/null)
  [ -n "$files" ] || return 1
  hit=0
  for f in $files; do
    # Comments are not code; strip // and the simple one-line /* */ before matching.
    sed -e 's://.*$::' -e 's:/\*[^*]*\*/::g' "$f" | nl -ba | while IFS= read -r line; do
      printf '%s\n' "$PATTERNS" | while IFS= read -r pat; do
        if printf '%s\n' "$line" | grep -Eq -e "$pat"; then
          printf '%s:%s\n' "$f" "$(printf '%s' "$line" | sed 's/^[[:space:]]*//')"
        fi
      done
    done
  done > "$TMP/hits"
  if [ -s "$TMP/hits" ]; then
    cat "$TMP/hits"
    return 2
  fi
  return 0
}

TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT

self_test() {
  fx="$TMP/fx"
  mkdir -p "$fx/control" "$fx/empty"
  printf '#include "unit.h"\nGLAY_Unit f(GLAY_Unit a, GLAY_Unit b, bool * c) { /* x.raw in a comment */ return glay_unit_add(a, b, c); } // a->raw too\n' > "$fx/control/ok.c"
  scan unit.h "$fx/control" > /dev/null || { echo "check-unit-ops: SELF-TEST FAILED: the clean control was refused" >&2; return 1; }
  n=0
  for plant in 'int f(GLAY_Unit a) { return a.raw + 1; }' 'int f(GLAY_Unit * a) { return a->raw; }' 'GLAY_Unit g(void) { GLAY_Unit u = {5}; return u; }' 'GLAY_Unit g(void) { return (GLAY_Unit){5}; }'; do
    n=$((n + 1))
    mkdir -p "$fx/p$n"
    printf '%s\n' "$plant" > "$fx/p$n/bad.c"
    out=$(scan unit.h "$fx/p$n"); rc=$?
    if [ $rc -ne 2 ] || ! printf '%s\n' "$out" | grep -q "bad.c:"; then
      echo "check-unit-ops: SELF-TEST FAILED: plant $n was not reported by file ($plant)" >&2
      return 1
    fi
  done
  scan unit.h "$fx/empty" > /dev/null; rc=$?
  [ $rc -eq 1 ] || { echo "check-unit-ops: SELF-TEST FAILED: an empty population did not fail" >&2; return 1; }
  return 0
}

self_test || exit 1
[ "${1:-}" = "--self-test-only" ] && { echo "check-unit-ops: self-test passed"; exit 0; }

[ $# -gt 0 ] || set -- src include
out=$(scan unit.h "$@"); rc=$?
case $rc in
  0) echo "check-unit-ops: ok"; exit 0 ;;
  1) echo "check-unit-ops: no source files were read under: $*" >&2; exit 1 ;;
  *) printf '%s\n' "$out" >&2
     echo "check-unit-ops: a length is read or built outside unit.h: use the saturating functions" >&2
     exit 1 ;;
esac
