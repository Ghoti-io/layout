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
# Put the math fonts the tests of src/math/ read into third_party/fonts/math/:
# every file FONTS (beside this script) names, checked against the SHA-256 it
# pins there. A `wpt:PATH` file is fetched from web-platform-tests/wpt at the
# commit in tools/fonts/WPT_COMMIT, an `https:` one from its address, and
# a `tar:URL!PATH` one is the file PATH of the archive at URL.
# third_party/ is excluded by .gitignore. A file that does not hash as pinned
# is removed and the script fails, naming it; one already there that does is
# kept, so this needs no network once it has run.

set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
dest="$root/third_party/fonts/math"
commit=$(cat "$root/tools/fonts/WPT_COMMIT")

hash_of() {
	sha256sum "$1" | cut -d' ' -f1
}

mkdir -p "$dest"
grep -v '^#' "$here/FONTS" | grep -v '^$' | while IFS='	' read -r name want source license; do
	file="$dest/$name"
	if [ -f "$file" ] && [ "$(hash_of "$file")" = "$want" ]; then
		printf 'have    %s\n' "$name"
		continue
	fi
	case "$source" in
	wpt:*) url="https://raw.githubusercontent.com/web-platform-tests/wpt/$commit/${source#wpt:}" ;;
	https:*) url="$source" ;;
	tar:*) url=${source#tar:}; url=${url%!*} ;;
	*)
		printf '%s: the source %s is none of wpt:, https: and tar:\n' "$name" "$source" >&2
		exit 1
		;;
	esac
	printf 'fetch   %s\n' "$name"
	case "$source" in
	tar:*) curl -fsSL "$url" | tar -xzO -f - "${source##*!}" >"$file.partial" ;;
	*) curl -fsSL -o "$file.partial" "$url" ;;
	esac
	got=$(hash_of "$file.partial")
	if [ "$got" != "$want" ]; then
		rm -f "$file.partial"
		printf '%s: SHA-256 %s, pinned %s\n' "$name" "$got" "$want" >&2
		exit 1
	fi
	mv "$file.partial" "$file"
done
