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
# Fetch the font the inline layout tests and the corpus answers are set in:
# Ahem, the web-platform-tests' test font, from web-platform-tests/wpt at the
# commit in tools/fonts/WPT_COMMIT, checked against the SHA-256 in
# tools/fonts/AHEM_SHA256 (the same bytes tools/corpus/PINS names, so the
# browsers' recordings and layout's answers are set in one font).
#
# It lands in third_party/fonts/Ahem.ttf, which .gitignore excludes. A file
# that does not hash as pinned is removed and the fetch fails, naming it. A
# file already there that hashes as pinned is kept, so this needs no network
# once it has run.
#
# Usage:  tools/fonts/fetch.sh [SOURCE]
#   SOURCE: a local Ahem.ttf to copy instead of fetching (it is checked the same way).

set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
dest="$root/third_party/fonts"
commit=$(cat "$root/tools/fonts/WPT_COMMIT")
want=$(cat "$root/tools/fonts/AHEM_SHA256")
file="$dest/Ahem.ttf"

hash_of() {
	sha256sum "$1" | cut -d' ' -f1
}

if [ -f "$file" ] && [ "$(hash_of "$file")" = "$want" ]; then
	printf 'have    Ahem.ttf @ %s\n' "$commit"
	exit 0
fi
mkdir -p "$dest"
rm -f "$file.partial"
if [ $# -ge 1 ]; then
	printf 'copy    Ahem.ttf from %s\n' "$1"
	cp "$1" "$file.partial"
else
	printf 'fetch   Ahem.ttf @ %s\n' "$commit"
	curl -fsSL -o "$file.partial" "https://raw.githubusercontent.com/web-platform-tests/wpt/$commit/fonts/Ahem.ttf"
fi
got=$(hash_of "$file.partial")
if [ "$got" != "$want" ]; then
	rm -f "$file.partial"
	printf 'Ahem.ttf: SHA-256 %s, pinned %s\n' "$got" "$want" >&2
	exit 1
fi
mv "$file.partial" "$file"
