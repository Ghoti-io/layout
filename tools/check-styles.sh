#!/bin/sh
#
# Fail if a source file of box generation or layout asks the styled tree for a style itself.
#
# Which style a node has where its boxes are is one question with one answer, glay__gen_style()
# (src/flow/gen_style.c): a place that asks the tree's callback instead gets the style the node has
# in the tree, and where the two differ nothing shows it but a wrong box. The callbacks that make a
# style from given parents, or for one fragment box, are the same question.
#
# A call that is right as it is, is listed in ALLOWED, by file and by the text of its line.
# An entry that no line needs any more fails, so that the list cannot outlive its reasons.
#
# The gate proves itself first, on every run, against fixtures it writes to a temporary
# directory, and refuses to scan the library unless the control passes, each plant is
# reported with its file and line, and the empty tree and a stale entry fail.
#
# Usage: check-styles.sh [--self-test-only]

set -u

PATTERNS='(->|\.)[[:space:]]*(style|style_with_parents|fragment_style)[[:space:]]*\('

# file<TAB>text of the line
ALLOWED='context.c	c->tree->fragment_style(c->tree->user, n, c->fragment_number, &style
fallback.c	t->style_with_parents(t->user, node, glay_box_pseudo(b)
gen_fragments.c	c->tree->style_with_parents(c->tree->user, of, pseudo, box, NULL'

# strip_comments <file>: the file with every comment blanked and string and character
# literals emptied (so neither a comment nor a string is matched), one output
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

# scan <allowed> <dir>  -> prints file:line:text for each hit; returns 1 when nothing was
# read (an empty population), 2 when there is a hit or a stale entry, 0 when clean.
scan() {
  allowed=$1
  files=$(find "$2" -type f \( -name '*.c' -o -name '*.h' -o -name '*.inc' \) ! -path '*/flow/gen_style.c' 2>/dev/null)
  [ -n "$files" ] || return 1
  for f in $files; do
    strip_comments "$f" | grep -a -n -E -e "$PATTERNS" | sed -e "s|^|$f:|"
  done > "$TMP/hits"
  : > "$TMP/stale"
  printf '%s\n' "$allowed" | while IFS="$TAB" read -r file text; do
    [ -n "$file" ] || continue
    # index(), not a pattern: the text of an entry is code.
    FILE="/$file:" TEXT="$text" awk '
      index($0, ENVIRON["FILE"]) && index($0, ENVIRON["TEXT"]) { used = 1; next }
      { print > (FILENAME ".next") }
      END { exit used ? 0 : 3 }' "$TMP/hits" || printf 'ALLOWED entry matches no line: %s: %s\n' "$file" "$text" >> "$TMP/stale"
    if [ -e "$TMP/hits.next" ]; then mv "$TMP/hits.next" "$TMP/hits"; else : > "$TMP/hits"; fi
  done
  cat "$TMP/hits" "$TMP/stale"
  if [ -s "$TMP/hits" ] || [ -s "$TMP/stale" ]; then
    return 2
  fi
  return 0
}

TAB=$(printf '\t')
TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT

self_test() {
  fx="$TMP/fx"
  mkdir -p "$fx/control/flow" "$fx/empty"
  # The control holds the near misses: a field, other functions and callbacks, a comment, and the
  # helper's own file. Its allowed line is allowed by file and text.
  printf '%s\n' \
    'int f(F * f) { return use(f->style) + glay__gen_style(c, n, p, &s, &v, e); } /* t->style(u) is a comment */' \
    'int g(T * t) { return t->anonymous_style(t->user, a, b, e) + t->kind(t->user, n); }' > "$fx/control/flow/ok.c"
  printf '%s\n' 'int h(T * t) { return t->style_with_parents(t->user, up); }' > "$fx/control/flow/given.c"
  printf '%s\n' 'int i(C * c) { return c->tree->style(c->tree->user, n); }' > "$fx/control/flow/gen_style.c"
  ok="given.c${TAB}t->style_with_parents(t->user, up)"
  scan "$ok" "$fx/control" > /dev/null || { echo "check-styles: SELF-TEST FAILED: the clean control was refused" >&2; return 1; }
  scan "$ok
ok.c${TAB}t->style(t->user" "$fx/control" > /dev/null; rc=$?
  [ $rc -eq 2 ] || { echo "check-styles: SELF-TEST FAILED: a stale entry of ALLOWED did not fail" >&2; return 1; }
  n=0
  for plant in 'int f(C * c) { return c->tree->style(c->tree->user, n, p, &s, &v, e); }' 'int f(T * t) { return t->style (t->user, n); }' \
      'int f(T t) { return t.style(t.user, n); }' 'int f(T * t) { return t->style_with_parents(t->user, n); }' \
      'int f(T * t) { return t->fragment_style(t->user, n, 1); }'; do
    n=$((n + 1))
    mkdir -p "$fx/p$n"
    printf '%s\n' "$plant" > "$fx/p$n/bad.c"
    out=$(scan '' "$fx/p$n"); rc=$?
    if [ $rc -ne 2 ] || ! printf '%s\n' "$out" | grep -q "bad.c:1"; then
      echo "check-styles: SELF-TEST FAILED: plant $n was not reported by file ($plant)" >&2
      return 1
    fi
  done
  scan '' "$fx/empty" > /dev/null; rc=$?
  [ $rc -eq 1 ] || { echo "check-styles: SELF-TEST FAILED: an empty population did not fail" >&2; return 1; }
  return 0
}

self_test || exit 1
[ "${1:-}" = "--self-test-only" ] && { echo "check-styles: self-test passed"; exit 0; }

out=$(scan "$ALLOWED" src/flow); rc=$?
case $rc in
  0) echo "check-styles: ok"; exit 0 ;;
  1) echo "check-styles: no source files were read under src/flow" >&2; exit 1 ;;
  *) printf '%s\n' "$out" >&2
     echo "check-styles: ask glay__gen_style() (src/flow/gen_style.c) for a style, so that there is one place that says which a node has" >&2
     exit 1 ;;
esac
