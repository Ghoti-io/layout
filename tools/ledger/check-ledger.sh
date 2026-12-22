#!/bin/sh
# The property ledger's gate (design.md §9).
#
# First the self-test: the generator is run on a small pin and rule set that it must accept (the control),
# then on one planted defect at a time, each of which it must refuse with its own message. A defect it
# accepts, or refuses for another reason, fails the gate, so the gate is seen to fail before it is trusted.
# Then the real check: markup's installed pin, read through pin-dump, must give exactly the ledger checked in.
#
# Usage: check-ledger.sh PIN-DUMP
set -u
here=$(dirname "$0")
gen="python3 $here/gen-ledger.py"
dump=${1:?usage: check-ledger.sh PIN-DUMP}
work=$(mktemp -d "${TMPDIR:-/tmp}/check-ledger.XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT INT TERM
failed=0
tab=$(printf '\t')

control() {
  printf 'P\twidth\tcss-sizing\tsize\tlonghand\t-\t<length-percentage> | auto\n' > "$work/pin"
  printf 'P\theight\tcss-sizing\tsize\tlonghand\t-\t<length-percentage> | auto\n' >> "$work/pin"
  printf 'P\tcolor\tcss-color\t-\tlonghand\t-\t<color>\n' >> "$work/pin"
  printf 'P\t-webkit-width\tcompat\t-\talias\twidth\t-\n' >> "$work/pin"
  printf 'P\tsizes\tcss-sizing\t-\tshorthand\t-\t<width> <height>\n' >> "$work/pin"
  printf 'P\tspeak\tcss-speech\t-\tlonghand\t-\tauto | never\n' >> "$work/pin"
  printf 'P\t--x\tcss-variables-1 (supplement)\t-\tlonghand\t-\t-\n' >> "$work/pin"
  printf 'T\tcolor\t-\t<named-color>\n' >> "$work/pin"
  printf 'S\tcss-sizing\t3\tCSS Box Sizing\n' >> "$work/pin"
  printf 'S\tcss-color\t1\tCSS Color\n' >> "$work/pin"
  printf 'S\tcompat\t1\tCompatibility\n' >> "$work/pin"
  printf 'S\tcss-speech\t1\tCSS Speech\n' >> "$work/pin"
  printf 'S\tcss-values\t0\tCSS Values and Units\n' >> "$work/pin"
  {
    printf 'module\tcss-sizing\tlayout\t3\t-\n'
    printf 'module\tcss-color\tpaint\t-\t5\n'
    printf 'module\tcompat\tlayout\t6\t-\n'
    printf 'module\tcss-speech\tnone\t-\t-\taural\n'
    printf 'module\tcss-variables-1 (supplement)\tnone\t-\t-\tmarkup substitutes custom properties\n'
    printf 'module\tcss-values\tlayout\t3\t-\tlengths resolved at use\n'
    printf 'group\tsize\tlayout\t3\t-\n'
    printf 'property\theight\tlayout\t3,6\t5b,5\tflex\n'
  } > "$work/rules"
  printf '# none\n' > "$work/impl"
}

run() { # run [--check] -> exit status; stderr in $work/err
  $gen --pin "$work/pin" --rules "$work/rules" --implemented "$work/impl" \
    --inc "$work/out.inc" --md "$work/out.md" "$@" 2> "$work/err"
}

expect_refusal() { # expect_refusal NAME MESSAGE-SUBSTRING
  if run; then
    echo "check-ledger: planted defect accepted: $1" >&2
    failed=1
  elif ! grep -qF -- "$2" "$work/err"; then
    echo "check-ledger: planted defect '$1' refused for another reason: $(cat "$work/err")" >&2
    failed=1
  fi
}

control
if ! run; then
  echo "check-ledger: the control was refused: $(cat "$work/err")" >&2
  failed=1
else
  # The control's answers: the alias takes its target's entry, the property rule beats the group rule, and
  # a length is found through the grammar.
  grep -q '^{"-webkit-width", "compat", GLAY_PROPERTY_LAYOUT, "3", "-", "width", false, true,' "$work/out.inc" &&
  grep -q '^{"height", "css-sizing", GLAY_PROPERTY_LAYOUT, "3,6", "5,5b", NULL, false, true,' "$work/out.inc" &&
  grep -q '^{"color", "css-color", GLAY_PROPERTY_PAINT, "-", "5", NULL, false, false,' "$work/out.inc" &&
  grep -q '^{"sizes", "css-sizing", GLAY_PROPERTY_SHORTHAND,' "$work/out.inc" &&
  grep -qF '| css-values | CSS Values and Units | layout | 3 | - | lengths resolved at use |' "$work/out.md" &&
  ! grep -qF '| css-sizing | CSS Box Sizing |' "$work/out.md" &&
  grep -qF '| In the pin | 5 |' "$work/out.md" ||
    { echo "check-ledger: the control's ledger is not the expected one" >&2; failed=1; }
  if ! run --check; then
    echo "check-ledger: --check refused the outputs it had just written" >&2
    failed=1
  fi
  printf '\n' >> "$work/out.md"
  if run --check || ! grep -qF 'out of date' "$work/err"; then
    echo "check-ledger: planted defect accepted: stale output" >&2
    failed=1
  fi
  # The pin gains a property in a module that has a rule: it is classified, and the ledger checked in is
  # out of date until it is regenerated (and the new row reviewed).
  run
  printf 'P	min-width	css-sizing	min-size	longhand	-	<length-percentage> | auto\n' >> "$work/pin"
  if run --check || ! grep -qF 'out of date' "$work/err"; then
    echo "check-ledger: planted defect accepted: the pin gained a property and the ledger still passed" >&2
    failed=1
  fi
fi

control; sed -i '/^module\tcss-speech/d' "$work/rules"
expect_refusal "pin module with no module rule" "module check: 1 pin module(s) named by no"
control; sed -i '/^module\tcss-values/d' "$work/rules"
expect_refusal "property-less specification with no module rule" "module check: 1 pin module(s) named by no"
control; sed -i '/^S\tcss-speech/d' "$work/pin"
expect_refusal "property source that is no specification" "a property's source is not a specification of the pin: css-speech"
control; sed -i '/^S/d' "$work/pin"
expect_refusal "pin with no specification list" "the pin lists no specification"
control; printf 'S\tcss-values\t0\tagain\n' >> "$work/pin"
expect_refusal "specification listed twice" "specification css-values listed twice"
control; sed -i 's/^module\tcss-values\tlayout\t3\t/module\tcss-values\tlayout\t-\t/' "$work/rules"
expect_refusal "property-less specification's rule with no step" "want a comma-separated list"
control; printf 'property\tmargin-top\tlayout\t3\t-\n' >> "$work/rules"
expect_refusal "rule for a property not in the pin" "property margin-top is not in the pin"
control; printf 'module\tcss-box\tlayout\t3\t-\n' >> "$work/rules"
expect_refusal "rule for a module not in the pin" "module css-box is not in the pin"
control; printf 'group\tmargin\tlayout\t3\t-\n' >> "$work/rules"
expect_refusal "rule for a group not in the pin" "group margin is not in the pin"
control; printf 'property\theight\tlayout\t3\t-\n' >> "$work/rules"
expect_refusal "two rules for one property" "a second property rule for height"
control; printf 'property\twidth\tlayout\t-\t-\n' >> "$work/rules"
expect_refusal "layout rule with no step" "want a comma-separated list"
control; printf 'property\twidth\tlayout\t10\t-\n' >> "$work/rules"
expect_refusal "layout rule with an unknown step" "want a comma-separated list"
control; printf 'property\twidth\tlayout\t7\t-\n' >> "$work/rules"
expect_refusal "layout rule naming step 7 and no slice of it" "want a comma-separated list"
control; printf 'property\twidth\tlayout\t3\t7\n' >> "$work/rules"
expect_refusal "painting step 7 with no slice of it" "painting steps '7'"
control; printf 'property\twidth\tlayout\t3,3\t-\n' >> "$work/rules"
expect_refusal "layout rule naming a step twice" "want a comma-separated list"
control; printf 'property\twidth\tlayout\t?\t-\n' >> "$work/rules"
expect_refusal "unscheduled rule with no note" "an unscheduled rule (\`?\`) needs a note"
control; printf 'property\twidth\tlayout\tout\t-\n' >> "$work/rules"
expect_refusal "out-of-scope rule with no note" "an out-of-scope rule (\`out\`) needs a note"
control; printf 'property\twidth\tlayout\tout\t-\truled out\n' >> "$work/rules"; printf 'width\tsaturate\tzero\n' > "$work/impl"
expect_refusal "implemented out-of-scope property" "width is listed as implemented but is out of scope"
control; printf 'property\tcolor\tpaint\t5\t5\n' >> "$work/rules"
expect_refusal "paint rule with a step" "a paint rule takes no step"
control; printf 'property\tcolor\tpaint\t-\t-\n' >> "$work/rules"
expect_refusal "paint rule with no painting step" "a paint rule needs the steps that draw it"
control; printf 'property\tspeak\tnone\t-\t5\tnobody\n' >> "$work/rules"
expect_refusal "none rule with a painting step" "a none rule takes no painting step"
control; printf 'property\twidth\tlayout\t3\t4\n' >> "$work/rules"
expect_refusal "unknown painting step" "painting steps '4'"
control; printf 'property\twidth\tlayout\t3\t5,5\n' >> "$work/rules"
expect_refusal "painting step named twice" "painting steps '5,5'"
control; printf 'property\tcolor\tpaint\t-\t?\n' >> "$work/rules"
expect_refusal "unscheduled painting rule with no note" "an unscheduled painting rule (\`?\`) needs a note"
control; printf 'property\tcolor\tnone\t-\t-\n' >> "$work/rules"
expect_refusal "none rule with no note" "a none rule needs a note"
control; printf 'property\tcolor\tsometimes\t-\t-\n' >> "$work/rules"
expect_refusal "unknown class" "unknown class 'sometimes'"
control; printf 'selector\tcolor\tpaint\t-\t5\n' >> "$work/rules"
expect_refusal "unknown kind" "unknown kind 'selector'"
control; printf 'property\tsizes\tlayout\t3\t-\n' >> "$work/rules"
expect_refusal "rule for a shorthand" "sizes is a shorthand; its classification is derived"
control; printf 'property\tcolor\n' >> "$work/rules"
expect_refusal "short rule row" "rule row has 2 fields, wants 6"
control; printf 'width\tsaturate\n' > "$work/impl"
expect_refusal "implemented with no rounding class" "implemented row has 2 fields"
control; printf 'width\tsaturate\tsideways\n' > "$work/impl"
expect_refusal "implemented with an unknown rounding class" "width has no rounding class"
control; printf 'width\tclamp\tzero\n' > "$work/impl"
expect_refusal "implemented with an unknown saturation class" "width has no saturation class"
control; printf 'color\tnot-a-length\tnot-a-length\n' > "$work/impl"
expect_refusal "implemented paint property" "color is listed as implemented but is a paint longhand entry"
control; printf 'property\twidth\tlayout\t?\t-\tno step yet\n' >> "$work/rules"; printf 'width\tsaturate\tzero\n' > "$work/impl"
expect_refusal "implemented unscheduled property" "width is listed as implemented but is unscheduled"
control; printf 'width\tsaturate\tzero\nwidth\tsaturate\tzero\n' > "$work/impl"
expect_refusal "implemented twice" "width listed twice"
control; printf 'Q\tnothing\n' >> "$work/pin"
expect_refusal "malformed pin record" "not a pin record"
control; printf 'P\t-webkit-x\tcompat\t-\talias\tnowhere\t-\n' >> "$work/pin"
expect_refusal "alias of nothing" "alias -webkit-x names 'nowhere'"

if [ "$failed" -ne 0 ]; then
  echo "check-ledger: the self-test failed; the gate is not trusted" >&2
  exit 1
fi

# The real check, against markup's installed pin.
if ! "$dump" > "$work/real-pin"; then
  echo "check-ledger: pin-dump failed" >&2
  exit 1
fi
if ! $gen --pin "$work/real-pin" --rules "$here/rules.tsv" --implemented "$here/implemented.tsv" \
    --inc "$here/../../src/core/property_ledger.inc" --md "$here/../../documentation/property-ledger.md" --check; then
  exit 1
fi
count=$(grep -c '^P' "$work/real-pin")
specs=$(grep -c '^S' "$work/real-pin")
echo "check-ledger: all $count properties and $specs specifications of the pin classified; the ledger is current; every planted defect refused"
