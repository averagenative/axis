#!/bin/sh
# with-navidrome.sh - run a command against a throwaway Navidrome
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/navidrome/with-navidrome.sh COMMAND [ARG...]
#
# Starts the server (up.sh), runs COMMAND with AXIS_TEST_NAVIDROME_URL
# and the other variables up.sh documents set (in its environment, never on
# a command line), and removes everything (down.sh) when COMMAND ends, fails
# or is interrupted.  A hangup, an interrupt or a termination stops COMMAND
# and cleans up at once: COMMAND runs in the background and the script waits
# for it, so that its traps run while it waits.  (A kill that cannot be
# caught leaves the container to stop by itself after 2 hours under podman;
# see up.sh.)  Exits with COMMAND's status.

set -u

if [ $# -eq 0 ]; then
	echo "usage: $0 COMMAND [ARG...]" >&2
	exit 2
fi

here=$(dirname "$0")
state=$(mktemp "${TMPDIR:-/tmp}/axis-navidrome-test-state.XXXXXX") || exit 1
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

# up.sh writes the state file only when it has finished; it removes what
# it made itself if it fails.  An empty state file means it failed.
if ! sh "$here/up.sh" "$state" || [ ! -s "$state" ]; then
	echo "with-navidrome: could not start Navidrome" >&2
	exit 1
fi

# shellcheck disable=SC1090
. "$state"
export AXIS_TEST_NAVIDROME_NAME AXIS_TEST_NAVIDROME_NETWORK \
	AXIS_TEST_NAVIDROME_MEDIA AXIS_TEST_NAVIDROME_URL \
	AXIS_TEST_NAVIDROME_USER AXIS_TEST_NAVIDROME_PASSWORD AXIS_TEST_NAVIDROME_API_KEY \
	AXIS_TEST_NAVIDROME_LISTENER AXIS_TEST_NAVIDROME_LISTENER_PASSWORD AXIS_TEST_NAVIDROME_RUNTIME

"$@" &
child=$!
wait "$child"
status=$?
child=
exit $status
