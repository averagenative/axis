#!/bin/sh
# with-slskd.sh - run a command against a throwaway slskd
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/slskd/with-slskd.sh VERSION MODE COMMAND [ARG...]
#
# Starts slskd (up.sh, which says what VERSION and MODE are and how it is kept
# from the Soulseek network), runs COMMAND with AXIS_TEST_SLSKD_URL and the
# other variables up.sh documents set in its environment, and removes
# everything (down.sh) when COMMAND ends, fails or is interrupted.  Exits with
# COMMAND's status.

set -u

if [ $# -lt 3 ]; then
	echo "usage: $0 VERSION MODE COMMAND [ARG...]" >&2
	exit 2
fi

here=$(dirname "$0")
version=$1
mode=$2
shift 2
state=$(mktemp "${TMPDIR:-/tmp}/axis-slskd-test-state.XXXXXX") || exit 1
child=

cleanup() {
	if [ -n "$child" ]; then
		kill "$child" 2>/dev/null
		wait "$child" 2>/dev/null
	fi
	sh "$here/down.sh" "$state"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

# (up.sh removes what it made itself when it fails, and leaves the file empty.)
if ! sh "$here/up.sh" "$state" "$version" "$mode" || [ ! -s "$state" ]; then
	echo "with-slskd: could not start slskd" >&2
	exit 1
fi

# shellcheck disable=SC1090
. "$state"
export AXIS_TEST_SLSKD_NAME AXIS_TEST_SLSKD_DIR AXIS_TEST_SLSKD_URL AXIS_TEST_SLSKD_KEY AXIS_TEST_SLSKD_VERSION \
	AXIS_TEST_SLSKD_MODE

"$@" &
child=$!
wait "$child"
status=$?
child=
exit $status
