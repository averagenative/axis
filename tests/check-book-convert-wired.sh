#!/bin/sh
# check-book-convert-wired.sh - the book converter's checks run on GitHub
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage (make check-book-convert-wired): tests/check-book-convert-wired.sh
#
# Checks that the two checks of the converter's helpers that need no test
# program are reached by the jobs on GitHub (add-books-module, design.md
# section 6e, "Stage 2c as built"), so that a change that puts a decrypting
# file into libmobi's list, or links libmobi or the mending entry into the
# daemon, cannot pass on green checks:
#
#  - make check-book-convert is a part of make check-without-tests (the job
#    of that name) and of make check without a shard;
#  - tests/check-container.sh runs make check-book-convert-image, after it
#    built the image;
#  - the packages of the image job include binutils, which that check reads
#    the helpers with (readelf).
#
# Reads the Makefile, the script and the package list; builds nothing.

set -u

root=${1:-$(dirname "$0")/..}
failed=0

pass() {
	echo "  ok      $1"
}

fail() {
	echo "  FAIL    $1" >&2
	failed=1
}

# recipe TARGET: the lines of the Makefile's rule for TARGET, up to the next
# line that does not begin with a tab.
recipe() {
	awk -v t="$1:" '$0 ~ "^" t {on = 1; next} on && /^(\t|ifeq|endif|else)/ {print; next} on {exit}' "$root/Makefile"
}

if recipe check-without-tests | grep -q 'check-book-convert\([^-]\|$\)'; then
	pass "make check-without-tests runs make check-book-convert"
else
	fail "make check-without-tests does not run make check-book-convert"
fi

if recipe check | grep -q 'check-book-convert\([^-]\|$\)'; then
	pass "make check runs make check-book-convert"
else
	fail "make check does not run make check-book-convert"
fi

if grep -q 'check-book-convert-image' "$root/tests/check-container.sh"; then
	pass "tests/check-container.sh runs make check-book-convert-image"
else
	fail "tests/check-container.sh does not run make check-book-convert-image"
fi

if grep -E '^CONTAINERS=' "$root/tests/ci-packages.sh" | grep -q binutils; then
	pass "the image job installs binutils"
else
	fail "the image job does not install binutils"
fi

[ "$failed" = 0 ] && echo "The converter's checks are reached by the jobs on GitHub."
exit "$failed"
