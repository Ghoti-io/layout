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
# Put the CLDR data tools/cldr/gen_quotes.py reads into third_party/cldr/:
# LICENSE and every main/<locale>/delimiters.json of the npm package
# tools/cldr/MANIFEST names, and nothing else, checked against the content
# digest pinned there (the MANIFEST defines it).
#
# With no argument the package is fetched from its URL and its archive checked
# against the pinned SHA-256 before anything is taken from it. SOURCE may be a
# copy of that archive (a .tgz), checked the same way, or a directory holding
# the archive already extracted (its top directory, `package/`): from a
# directory the archive's SHA-256 cannot be checked, and the content digest is
# the whole check.
#
# third_party/ is excluded by .gitignore. When third_party/cldr/ already holds
# files whose content digest is the pinned one they are kept, so this needs no
# network once it has run. Otherwise what is there is removed first. When what
# it puts there does not match, it removes what it wrote and fails, naming the
# digest.
#
# Usage:  tools/cldr/fetch.sh [SOURCE]

set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
manifest="$root/tools/cldr/MANIFEST"
dest="$root/third_party/cldr"
work="$dest.partial"
tgz="$root/third_party/cldr.tgz.partial"
source=${1:-}

pin() {
	awk -F'\t' -v k="$1" '!/^#/ && $1 == k { print $2 }' "$manifest"
}

package=$(pin package)
version=$(pin version)
url=$(pin url)
want_tgz=$(pin sha256)
want=$(pin content)

hash_of() {
	sha256sum "$1" | cut -d' ' -f1
}

# The content digest of directory $1 (the MANIFEST's definition, over every
# regular file under it); fails when $1 holds anything that is neither a
# regular file nor a directory.
digest_of() {
	if [ -n "$(cd "$1" && find . ! -type f ! -type d)" ]; then
		printf '%s: holds something that is not a regular file\n' "$1" >&2
		return 1
	fi
	(cd "$1" && find . -type f | sed 's|^\./||' | LC_ALL=C sort | xargs -d '\n' sha256sum) | sha256sum | cut -d' ' -f1
}

fail() {
	rm -rf "$work" "$tgz"
	printf '%s\n' "$1" >&2
	exit 1
}

if [ -d "$dest" ]; then
	got=$(digest_of "$dest" || true)
	if [ "$got" = "$want" ]; then
		printf 'have    %s %s\n' "$package" "$version"
		exit 0
	fi
	printf 'stale   third_party/cldr: content digest %s, pinned %s\n' "${got:-none}" "$want"
	rm -rf "$dest"
fi

rm -rf "$work" "$tgz"
mkdir -p "$work"

if [ -n "$source" ] && [ -d "$source" ]; then
	printf 'copy    %s %s from %s\n' "$package" "$version" "$source"
	[ -f "$source/LICENSE" ] || fail "$source: no LICENSE; is this the package's top directory?"
	(cd "$source" && tar -cf - LICENSE main/*/delimiters.json) | (cd "$work" && tar -xf -) \
		|| fail "$source: could not copy LICENSE and main/*/delimiters.json"
else
	if [ -n "$source" ]; then
		[ -f "$source" ] || fail "$source: neither a file nor a directory"
		printf 'copy    %s %s from %s\n' "$package" "$version" "$source"
		cp "$source" "$tgz"
	else
		printf 'fetch   %s %s\n' "$package" "$version"
		curl -fsSL -o "$tgz" "$url" || fail "$url: fetch failed"
	fi
	got=$(hash_of "$tgz")
	[ "$got" = "$want_tgz" ] || fail "$package-$version.tgz: SHA-256 $got, pinned $want_tgz"
	tar -xzf "$tgz" -C "$work" --strip-components=1 --wildcards \
		'package/LICENSE' 'package/main/*/delimiters.json' \
		|| fail "$package-$version.tgz: could not extract LICENSE and main/*/delimiters.json"
	rm -f "$tgz"
fi

got=$(digest_of "$work") || fail "$package $version: the files taken hold something that is not a regular file"
[ "$got" = "$want" ] || fail "$package $version: content digest $got, pinned $want (tools/cldr/MANIFEST)"
mv "$work" "$dest"
printf 'got     %s %s (%s files)\n' "$package" "$version" "$(pin files)"
