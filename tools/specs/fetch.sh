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
# Put the specification text layout is held to into third_party/specs/: every
# Editor's Draft tools/specs/DRAFTS_SHA256 names, as its Bikeshed source in
# w3c/csswg-drafts at the commit in tools/specs/DRAFTS_COMMIT, checked against
# the SHA-256 pinned there. A ruling in tools/corpus/rulings.tsv that cites a
# section is read against this text, not against the rendered pages at
# drafts.csswg.org, which follow the newest commit.
#
# third_party/ is excluded by .gitignore. A file already there that hashes as
# pinned is kept, so this needs no network once it has run. A file that does
# not hash as pinned is removed and the script fails, naming it; a file in
# third_party/specs/ that the manifest does not list fails it too.
#
# Usage:  tools/specs/fetch.sh

set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
dest="$root/third_party/specs"
manifest="$root/tools/specs/DRAFTS_SHA256"
commit=$(cat "$root/tools/specs/DRAFTS_COMMIT")

hash_of() {
	sha256sum "$1" | cut -d' ' -f1
}

entries() {
	grep -v '^#' "$manifest" | grep -v '^$'
}

mkdir -p "$dest"

missing=""
for entry in $(entries | cut -f2); do
	want=$(entries | awk -F'\t' -v n="$entry" '$2 == n { print $1 }')
	if [ -f "$dest/$entry" ] && [ "$(hash_of "$dest/$entry")" = "$want" ]; then
		printf 'have    %s\n' "$entry"
	else
		missing="$missing $(entries | awk -F'\t' -v n="$entry" '$2 == n { print $3 }')"
	fi
done

if [ -n "$missing" ]; then
	src="$dest.src"
	rm -rf "$src"
	mkdir -p "$src"
	printf 'fetch   csswg-drafts @ %s:%s\n' "$commit" "$missing"
	git -C "$src" init --quiet
	git -C "$src" remote add origin https://github.com/w3c/csswg-drafts.git
	git -C "$src" sparse-checkout init --no-cone
	# shellcheck disable=SC2086 # one path per word
	git -C "$src" sparse-checkout set $(for p in $missing; do printf '/%s ' "$p"; done)
	git -C "$src" fetch --quiet --depth 1 --filter=blob:none origin "$commit"
	git -C "$src" checkout --quiet --detach FETCH_HEAD
	got=$(git -C "$src" rev-parse HEAD)
	if [ "$got" != "$commit" ]; then
		rm -rf "$src"
		printf 'csswg-drafts: checked out %s, pinned %s\n' "$got" "$commit" >&2
		exit 1
	fi
	entries | while IFS='	' read -r want name path; do
		case " $missing " in *" $path "*) ;; *) continue ;; esac
		if [ ! -f "$src/$path" ]; then
			rm -rf "$src"
			printf 'csswg-drafts: %s is not in commit %s\n' "$path" "$commit" >&2
			exit 1
		fi
		if [ "$(hash_of "$src/$path")" != "$want" ]; then
			rm -rf "$src" "$dest/$name"
			printf 'csswg-drafts: %s does not hash as pinned (%s)\n' "$path" "$want" >&2
			exit 1
		fi
		cp "$src/$path" "$dest/$name"
		printf 'got     %s\n' "$name"
	done
	rm -rf "$src"
fi

bad=0
for f in "$dest"/*; do
	[ -e "$f" ] || continue
	if ! entries | cut -f2 | grep -qx "$(basename "$f")"; then
		printf 'specs: %s is not in tools/specs/DRAFTS_SHA256\n' "$(basename "$f")" >&2
		bad=1
	fi
done
exit $bad
