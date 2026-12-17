#!/bin/sh
# check-libmobi-pin.sh - the pin of libmobi stops every build it should
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage (make check-libmobi-pin): tests/check-libmobi-pin.sh SOURCE...
#
# SOURCE... are the Makefile's LIBMOBI_SOURCES.  Runs
# deps/libmobi-config/prepare.sh, the build's first step for libmobi, on
# copies of the pinned files in a scratch folder (never on the submodule),
# without .git (as in the image's build), and checks (add-books-module,
# design.md section 6e, "The pin"; test 13.71): the copy as pinned passes and
# is patched; a changed or a missing pinned file, the test file too, fails
# naming it; an empty deps/libmobi fails with the message that says what to
# run; a patch that does not apply fails naming it; a source of the list
# that the pin does not name fails.  Needs the submodule checked out.

set -u

root=$(cd "$(dirname "$0")/.." && pwd)
prepare=$root/deps/libmobi-config/prepare.sh
failed=0

pass() {
	echo "  ok      $1"
}

fail() {
	echo "  FAIL    $1" >&2
	failed=1
}

[ -f "$root/deps/libmobi/src/mobi.h" ] || {
	echo "check-libmobi-pin: deps/libmobi is empty: run 'git submodule update --init'" >&2
	exit 1
}

scratch=$(mktemp -d) || exit 1
trap 'rm -rf "$scratch"' EXIT

# fresh: a scratch tree with the pinned files, the pin and the patches.
fresh() {
	rm -rf "$scratch/tree"
	mkdir -p "$scratch/tree/deps/patches/libmobi" || exit 1
	grep -E '^[0-9a-f]{64}  deps/libmobi/' "$root/deps/libmobi.pin" | sed 's#^[0-9a-f]*  ##' |
	while read -r file; do
		mkdir -p "$scratch/tree/$(dirname "$file")" && cp "$root/$file" "$scratch/tree/$file" || exit 1
	done || exit 1
	cp "$root/deps/libmobi.pin" "$scratch/tree/deps/libmobi.pin" || exit 1
	cp "$root"/deps/patches/libmobi/*.patch "$scratch/tree/deps/patches/libmobi/" || exit 1
}

# run: prepare.sh in the scratch tree; its message in $scratch/said.
run() {
	(cd "$scratch/tree" && sh "$prepare" "$scratch/out" "$@") > "$scratch/said" 2>&1
}

expect_refused() {
	description=$1
	words=$2
	shift 2
	if run "$@"; then
		fail "$description: the build went on"
	elif grep -qF "$words" "$scratch/said"; then
		pass "$description"
	else
		fail "$description: it said: $(head -n 3 "$scratch/said")"
	fi
}

fresh
if [ -e "$scratch/tree/deps/libmobi/.git" ]; then
	fail "the scratch copy has a .git"
fi
if run "$@" && [ -f "$scratch/out/prepared" ] && ! cmp -s "$scratch/out/src/util.c" "$root/deps/libmobi/src/util.c"; then
	pass "the pinned files, with no .git, are checked, copied and patched"
else
	fail "the pinned files were refused or not patched: $(head -n 3 "$scratch/said")"
fi
if [ -e "$scratch/out/src/encryption.c" ] || [ -e "$scratch/out/src/miniz.c" ] || [ -e "$scratch/out/tests" ]; then
	fail "the build's copy holds a file the pin does not name for the build"
else
	pass "the build's copy holds only the pinned sources and headers"
fi

fresh
printf '/* changed */\n' >> "$scratch/tree/deps/libmobi/src/read.c"
expect_refused "a changed source stops the build, named" "src/read.c: FAILED" "$@"

fresh
rm "$scratch/tree/deps/libmobi/src/mobi.h" "$scratch/tree/deps/libmobi/src/util.h"
mkdir -p "$scratch/tree/deps/libmobi/src" && cp "$root/deps/libmobi/src/mobi.h" "$scratch/tree/deps/libmobi/src/"
expect_refused "a missing header stops the build, named" "src/util.h" "$@"

fresh
printf 'x' >> "$scratch/tree/deps/libmobi/tests/samples/sample-drm-v1.mobi"
expect_refused "a changed test file stops the build, named" "sample-drm-v1.mobi: FAILED" "$@"

fresh
rm "$scratch/tree/deps/libmobi/tests/samples/sample-drm-v1.mobi"
expect_refused "a missing test file stops the build, named" "sample-drm-v1.mobi" "$@"

fresh
rm -rf "$scratch/tree/deps/libmobi"
mkdir -p "$scratch/tree/deps/libmobi"
expect_refused "an empty deps/libmobi stops the build" "deps/libmobi is empty: run 'git submodule update --init'" "$@"

fresh
cat > "$scratch/tree/deps/patches/libmobi/0099-does-not-apply.patch" <<'EOF'
--- a/src/util.c
+++ b/src/util.c
@@ -1,3 +1,3 @@
-this line is not in util.c
+nor is this one
 nor this
EOF
expect_refused "a patch that does not apply stops the build, named" "0099-does-not-apply.patch does not apply" "$@"

fresh
expect_refused "a source the pin does not name stops the build" "encryption.c is not pinned" "$@" encryption.c

if [ "$failed" = 0 ]; then
	echo "The checks of libmobi's pin passed."
fi
exit "$failed"
