#!/bin/sh
# prepare.sh - libmobi's pinned files, checked, copied and patched for a build
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage (from the repository's root, as the Makefile runs it):
#   sh deps/libmobi-config/prepare.sh DEST SOURCE...
#
# 1. deps/libmobi must be checked out: when it is empty, says so and fails.
# 2. Every line of deps/libmobi.pin that is a SHA-256 and a path is checked
#    with `sha256sum --check`; a missing or changed file fails, named.  No
#    .git is read, so this works in the image's build too.
# 3. Each SOURCE (a file name of deps/libmobi/src, the Makefile's
#    LIBMOBI_SOURCES) must be pinned.
# 4. The pinned files of deps/libmobi/src (not the test file after the line
#    "test") are copied into DEST/src, fresh, and deps/patches/libmobi/*.patch
#    applied to that copy with `patch -p1`, in the order of their names; a
#    patch that does not apply fails, named.  The submodule is never changed.
# 5. DEST/prepared is written last: the build's stamp.
#
# The paths can be changed for the tests of this script (make
# check-libmobi-pin): AXIS_LIBMOBI_DIR (deps/libmobi), AXIS_LIBMOBI_PIN
# (deps/libmobi.pin) and AXIS_LIBMOBI_PATCHES (deps/patches/libmobi).

set -u

dest=${1:?usage: $0 DEST SOURCE...}
shift
dir=${AXIS_LIBMOBI_DIR:-deps/libmobi}
pin=${AXIS_LIBMOBI_PIN:-deps/libmobi.pin}
patches=${AXIS_LIBMOBI_PATCHES:-deps/patches/libmobi}

fail() {
	echo "libmobi: $*" >&2
	exit 1
}

[ -f "$dir/src/mobi.h" ] || fail "$dir is empty: run 'git submodule update --init'"
[ -f "$pin" ] || fail "$pin is missing"
grep -Eqx 'tag v[0-9.]+' "$pin" || fail "$pin has no line 'tag'"
grep -Eqx 'commit [0-9a-f]{40}' "$pin" || fail "$pin has no line 'commit'"
grep -qx 'test' "$pin" || fail "$pin has no line 'test'"

# The pinned files, as the pin names them (paths from the repository's
# root, under deps/libmobi), are read from $dir.
sums=$(mktemp) || exit 1
trap 'rm -f "$sums"' EXIT
grep -E '^[0-9a-f]{64}  deps/libmobi/' "$pin" | sed "s#  deps/libmobi/#  $dir/#" > "$sums"
[ -s "$sums" ] || fail "$pin lists no file"
if ! out=$(sha256sum --check --strict "$sums" 2>&1); then
	echo "$out" | grep -v ': OK$' >&2
	fail "the files of $dir do not match $pin (a move to another release changes both)"
fi
if grep -Ev '^(#.*|tag v[0-9.]+|commit [0-9a-f]{40}|test|[0-9a-f]{64}  deps/libmobi/[A-Za-z0-9_./-]+|)$' "$pin" >&2; then
	fail "$pin has a line of no known form (above)"
fi

for source in "$@"; do
	grep -Eq "^[0-9a-f]{64}  deps/libmobi/src/$source\$" "$pin" || fail "$source is not pinned in $pin"
done

rm -rf "$dest/src" "$dest/prepared" || exit 1
mkdir -p "$dest/src" || exit 1
# The pinned files of src/, up to the line "test".
sed '/^test$/q' "$pin" | grep -E '^[0-9a-f]{64}  deps/libmobi/src/' | sed 's#^[0-9a-f]*  deps/libmobi/##' |
while read -r file; do
	cp "$dir/$file" "$dest/$file" || exit 1
done || fail "the pinned files could not be copied into $dest"

for patch in "$patches"/*.patch; do
	[ -f "$patch" ] || continue
	patch -p1 --batch --forward --quiet --no-backup-if-mismatch -d "$dest" < "$patch" >&2 ||
		fail "$patch does not apply to libmobi's pinned files"
done

: > "$dest/prepared" || exit 1
