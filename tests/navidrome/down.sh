#!/bin/sh
# down.sh - remove what up.sh made
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/navidrome/down.sh STATEFILE
#
# Removes the container, the network and the music directory named in
# STATEFILE, then STATEFILE itself.  Safe to run twice.  It touches only
# names that start with axis-navidrome-test-.

set -u

if [ $# -ne 1 ]; then
	echo "usage: $0 STATEFILE" >&2
	exit 2
fi
state=$1
[ -f "$state" ] || exit 0

AXIS_TEST_NAVIDROME_NAME=
AXIS_TEST_NAVIDROME_NETWORK=
AXIS_TEST_NAVIDROME_MEDIA=
AXIS_TEST_NAVIDROME_RUNTIME=podman
# shellcheck disable=SC1090
. "$state"
runtime=$AXIS_TEST_NAVIDROME_RUNTIME

case $AXIS_TEST_NAVIDROME_NAME in
axis-navidrome-test-*) $runtime rm -f "$AXIS_TEST_NAVIDROME_NAME" >/dev/null 2>&1 ;;
esac
case $AXIS_TEST_NAVIDROME_NETWORK in
axis-navidrome-test-net-*) $runtime network rm "$AXIS_TEST_NAVIDROME_NETWORK" >/dev/null 2>&1 ;;
esac
case $AXIS_TEST_NAVIDROME_MEDIA in
*/axis-navidrome-test-media.*) rm -rf -- "$AXIS_TEST_NAVIDROME_MEDIA" ;;
esac
rm -f -- "$state"
exit 0
