#!/bin/sh
#
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout.
#
# Ghoti.io Layout is free software: you can redistribute it and/or modify it
# under the terms of the GNU Lesser General Public License version 3 as
# published by the Free Software Foundation.
#
# Ghoti.io Layout is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
# or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
# License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Put the texts and tables tools/math/gen_operators.py reads into
# third_party/mathml/: MathML Core's source, the tables it includes, and the
# web platform tests' own reading of the operator dictionary. Each comes from
# the repository and commit tools/math/SOURCES names beside it, and is checked
# against the SHA-256 pinned there.
#
# third_party/ is excluded by .gitignore. A file already there that hashes as
# pinned is kept, so this needs no network once it has run. A file that does
# not hash as pinned is removed and the script fails, naming it; a file in
# third_party/mathml/ that tools/math/SOURCES does not list fails it too.
#
# Usage:  tools/math/fetch.sh

set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
dest="$root/third_party/mathml"
sources="$root/tools/math/SOURCES"

hash_of() {
	sha256sum "$1" | cut -d' ' -f1
}

entries() {
	grep -v '^#' "$sources" | grep -v '^$'
}

mkdir -p "$dest"

entries | while IFS='	' read -r want name repo commit path; do
	if [ -f "$dest/$name" ] && [ "$(hash_of "$dest/$name")" = "$want" ]; then
		printf 'have    %s\n' "$name"
		continue
	fi
	rm -f "$dest/$name"
	url="https://raw.githubusercontent.com/$repo/$commit/$path"
	printf 'fetch   %s\n' "$url"
	if ! curl -fsSL -o "$dest/$name" "$url"; then
		rm -f "$dest/$name"
		printf '%s: fetch failed\n' "$url" >&2
		exit 1
	fi
	got=$(hash_of "$dest/$name")
	if [ "$got" != "$want" ]; then
		rm -f "$dest/$name"
		printf '%s: SHA-256 %s, pinned %s (tools/math/SOURCES)\n' "$name" "$got" "$want" >&2
		exit 1
	fi
done

bad=0
for f in "$dest"/*; do
	[ -e "$f" ] || continue
	if ! entries | cut -f2 | grep -qxF "$(basename "$f")"; then
		printf 'mathml: %s is not in tools/math/SOURCES\n' "$(basename "$f")" >&2
		bad=1
	fi
done
exit $bad
