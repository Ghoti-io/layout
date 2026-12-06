#!/bin/sh
#
# Fail if layout code resolves a percentage with its own arithmetic.
#
# A computed percentage is resolved against its basis by markup, through
# gmark_css_percentage_resolve() or gmark_css_math_resolve() (design.md §2.1), which
# round the product once and keep the remainder a folded calculation left. The same
# product computed here as `p / 100 * basis` in a double lands a ulp low at a 1/64
# boundary and truncates a unit short. So no source file divides by 100, multiplies
# by 0.01, or reads the folded remainder (`number_lo`) markup keeps for its own use.
#
# The gate proves itself first, on every run, against fixtures it writes to a
# temporary directory (a clean control, one plant per pattern, and an empty tree) and
# refuses to scan the library unless the control passes, each plant is reported with
# its file and line, and the empty tree fails.
#
# Usage: check-percent.sh [--self-test-only] [dir...]     (default dirs: src include)

set -u

PATTERNS='/[[:space:]]*100(\.0*)?[fFlL]?([^0-9.eExX_A-Za-z]|$)
\*[[:space:]]*0?\.01[fFlL]?([^0-9]|$)
(\.|->)number_lo([^A-Za-z0-9_]|$)'

# strip_comments <file>: the file with every comment blanked and string and character
# literals emptied (so neither a comment nor a "a/100" string is matched), one output
# line per input line.
strip_comments() {
  awk '
    BEGIN { inblock = 0 }
    {
      out = ""; i = 1; n = length($0)
      while (i <= n) {
        c = substr($0, i, 1); d = substr($0, i, 2)
        if (inblock) {
          if (d == "*/") { inblock = 0; i += 2 } else i++
          continue
        }
        if (d == "/*") { inblock = 1; out = out " "; i += 2; continue }
        if (d == "//") break
        if (c == "\"" || c == "\047") {
          q = c; out = out q; i++
          while (i <= n) {
            e = substr($0, i, 1)
            if (e == "\\") { i += 2; continue }
            i++
            if (e == q) break
          }
          out = out q
          continue
        }
        out = out c; i++
      }
      print out
    }' "$1"
}

# scan <dir>...  -> prints file:line:text for each hit; returns 1 when nothing was read
# (an empty population), 2 when there is a hit, 0 when clean.
scan() {
  files=$(find "$@" -type f \( -name '*.c' -o -name '*.h' -o -name '*.inc' \) 2>/dev/null)
  [ -n "$files" ] || return 1
  for f in $files; do
    # Comments are not code: strip_comments blanks them, block comments across lines
    # included, and keeps the line count so a hit names the right line.
    strip_comments "$f" | nl -ba | while IFS= read -r line; do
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
  # The control holds the near misses the patterns must not take: 1000, 100px in a string,
  # a division by 1001, 0.015, a field named number_lot, and the forbidden forms in comments.
  printf '%s\n' \
    'double f(double a) { return a / 1000 + a / 1001.0 + a * 0.015; } /* a / 100 here is a comment */' \
    'int g(int n) { return n / 64; } // p / 100 * basis, in a comment' \
    'struct s { double number_lot; }; double h(struct s * x) { return x->number_lot; }' \
    'const char * t = "a/100x /* not a comment"; int k = 100;' \
    '/*' ' * p / 100 * basis, a block comment over lines' ' */' 'int m = 1;' > "$fx/control/ok.c"
  scan "$fx/control" > /dev/null || { echo "check-percent: SELF-TEST FAILED: the clean control was refused" >&2; return 1; }
  n=0
  for plant in 'double f(double p, double b) { return p / 100 * b; }' 'double f(double p, double b) { return p/100.0*b; }' \
      'float f(float p) { return p / 100.0f; }' 'double f(double p, double b) { return p * 0.01 * b; }' \
      'double f(double p, double b) { return b * .01 * p; }' 'double f(const V * v) { return v->number_lo; }' \
      'double f(V v) { return v.number_lo; }' \
      '  *out = p / 100 * b;'; do
    n=$((n + 1))
    mkdir -p "$fx/p$n"
    printf '%s\n' "$plant" > "$fx/p$n/bad.c"
    out=$(scan "$fx/p$n"); rc=$?
    if [ $rc -ne 2 ] || ! printf '%s\n' "$out" | grep -q "bad.c:"; then
      echo "check-percent: SELF-TEST FAILED: plant $n was not reported by file ($plant)" >&2
      return 1
    fi
  done
  # Code after a block comment closes, on the comment's last line, is code.
  mkdir -p "$fx/multi"
  printf '%s\n' '/* a block' '   comment */ double f(double p) { return p / 100; }' > "$fx/multi/bad.c"
  out=$(scan "$fx/multi"); rc=$?
  if [ $rc -ne 2 ] || ! printf '%s\n' "$out" | grep -q "bad.c:2"; then
    echo "check-percent: SELF-TEST FAILED: code after a multi-line comment was not reported at its line" >&2
    return 1
  fi
  scan "$fx/empty" > /dev/null; rc=$?
  [ $rc -eq 1 ] || { echo "check-percent: SELF-TEST FAILED: an empty population did not fail" >&2; return 1; }
  return 0
}

self_test || exit 1
[ "${1:-}" = "--self-test-only" ] && { echo "check-percent: self-test passed"; exit 0; }

[ $# -gt 0 ] || set -- src include
out=$(scan "$@"); rc=$?
case $rc in
  0) echo "check-percent: ok"; exit 0 ;;
  1) echo "check-percent: no source files were read under: $*" >&2; exit 1 ;;
  *) printf '%s\n' "$out" >&2
     echo "check-percent: a percentage is resolved outside markup: use glay_length_resolve()" >&2
     exit 1 ;;
esac
