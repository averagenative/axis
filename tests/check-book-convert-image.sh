#!/bin/sh
# check-book-convert-image.sh - the MOBI converter's helpers in a built image
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: AXIS_CONTAINER_RUNTIME=podman AXIS_CONTAINER_IMAGE=axis:VERSION \
#          tests/check-book-convert-image.sh   (or: make check-book-convert-image)
#
# Checks an image that is built already (make container), from inside it
# (add-books-module, design.md section 6e, "The image"; task 13.10):
#
#  - /usr/lib/axis/helpers holds axis-book-convert, axis-book-normalise and
#    libmobi.so.0, and nothing else; each helper has RUNPATH $ORIGIN, and
#    the converter alone needs libmobi.so.0;
#  - both helpers say their version and pass their self-test as the image's
#    user, under production's limits (prlimit: an address space of 512 MiB
#    and a CPU limit of 60 s, hard 65, for the converter; 1 GiB and 120 s,
#    hard 125, for the normaliser), with no network;
#  - tests/check-release.sh --helpers passes on copies of the three files;
#  - /usr/share/doc/axis/third-party/libmobi holds COPYING, GPL-3.0.txt,
#    NOTICE, config.h, libmobi.pin, the patches and the pinned sources
#    under source/, and not the pin's test file.

set -u

runtime=${AXIS_CONTAINER_RUNTIME:-}
image=${AXIS_CONTAINER_IMAGE:?AXIS_CONTAINER_IMAGE is not set}
failed=0

[ -n "$runtime" ] || { echo "check-book-convert-image: no container runtime (podman or docker) is installed" >&2; exit 1; }
"$runtime" image inspect "$image" >/dev/null 2>&1 || {
	echo "check-book-convert-image: the image $image is not built: run 'make container' first" >&2
	exit 1
}

pass() {
	echo "  ok      $1"
}

fail() {
	echo "  FAIL    $1" >&2
	failed=1
}

# in COMMAND...: runs a shell command in a fresh container of the image.
in_image() {
	"$runtime" run --rm --network none --entrypoint /bin/sh "$image" -c "$1"
}

listed=$(in_image 'ls -A /usr/lib/axis/helpers' 2>&1 | sort | tr '\n' ' ')
if [ "$listed" = "axis-book-convert axis-book-normalise libmobi.so.0 " ]; then
	pass "/usr/lib/axis/helpers holds the two helpers and libmobi.so.0"
else
	fail "/usr/lib/axis/helpers holds: $listed"
fi

if in_image 'cd /usr/lib/axis/helpers &&
	./axis-book-convert --version && ./axis-book-normalise --version &&
	prlimit --as=536870912 --cpu=60:65 -- ./axis-book-convert --self-test &&
	prlimit --as=1073741824 --cpu=120:125 -- ./axis-book-normalise --self-test 4>/dev/null'; then
	pass "both helpers say their version and pass their self-test under production's limits"
else
	fail "a helper did not say its version or did not pass its self-test in the image"
fi

if in_image 'id -u' | grep -qx 0; then
	fail "the image runs as root"
fi

scratch=$(mktemp -d) || exit 1
trap 'rm -rf "$scratch"' EXIT
container=$("$runtime" create "$image") || { echo "check-book-convert-image: the image could not be created" >&2; exit 1; }
for f in axis-book-convert axis-book-normalise libmobi.so.0; do
	"$runtime" cp "$container:/usr/lib/axis/helpers/$f" "$scratch/$f" >/dev/null || fail "$f could not be copied out"
done
"$runtime" cp "$container:/usr/share/doc/axis/third-party" "$scratch/third-party" >/dev/null ||
	fail "/usr/share/doc/axis/third-party could not be copied out"
"$runtime" rm "$container" >/dev/null

for f in axis-book-convert axis-book-normalise; do
	if readelf -dW "$scratch/$f" | grep -q 'RUNPATH.*\[\$ORIGIN\]'; then
		pass "$f has RUNPATH \$ORIGIN"
	else
		fail "$f has no RUNPATH \$ORIGIN"
	fi
done
if readelf -dW "$scratch/axis-book-convert" | grep -q 'NEEDED.*\[libmobi\.so\.0\]' &&
   ! readelf -dW "$scratch/axis-book-normalise" | grep -q 'libmobi'; then
	pass "the converter alone needs libmobi.so.0"
else
	fail "the converter does not need libmobi.so.0, or the normaliser does"
fi

if sh "$(dirname "$0")/check-release.sh" --helpers "$scratch" >"$scratch/release.log" 2>&1; then
	pass "the release check passes on the image's helpers and library"
else
	fail "the release check fails on the image's helpers: $(tail -n 3 "$scratch/release.log")"
fi

doc=$scratch/third-party/libmobi
for f in COPYING GPL-3.0.txt NOTICE config.h libmobi.pin source/src/read.c source/src/mobi.h; do
	[ -f "$doc/$f" ] || fail "the third-party folder has no libmobi/$f"
done
if ls "$doc"/patches/*.patch >/dev/null 2>&1; then
	pass "the third-party folder holds libmobi's licence, notice, header, pin, patches and sources"
else
	fail "the third-party folder has no patches"
fi
if find "$doc" -name '*.mobi' | grep -q .; then
	fail "the third-party folder holds the pin's test file"
else
	pass "the third-party folder holds no test file"
fi

if [ "$failed" = 0 ]; then
	echo "The checks of the helpers in the image passed."
fi
exit "$failed"
