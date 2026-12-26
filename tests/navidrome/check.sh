#!/bin/sh
# check.sh - run the live Navidrome check
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/navidrome/with-navidrome.sh sh tests/navidrome/check.sh PROGRAM
#
# Runs inside with-navidrome.sh (AXIS_TEST_NAVIDROME_URL and the rest are
# set): PROGRAM, the live check (tests/navidrome/test-navidrome-live.c),
# tells the server of a new album the way the daemon does and asserts what
# the server lists.

set -eu

if [ $# -ne 1 ]; then
	echo "usage: $0 PROGRAM" >&2
	exit 2
fi
exec "$1"
