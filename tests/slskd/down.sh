#!/bin/sh
# down.sh - remove what up.sh made
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/slskd/down.sh STATEFILE
#
# Removes the containers, the network and the directory named in STATEFILE, then
# STATEFILE itself.  Safe to run twice.  It touches only names that start with
# axis-slskd-test-.  With AXIS_TEST_SLSKD_KEEP set, the directory (slskd's
# configuration and database) and STATEFILE stay, to be read.

set -u

if [ $# -ne 1 ]; then
	echo "usage: $0 STATEFILE" >&2
	exit 2
fi
state=$1
[ -f "$state" ] || exit 0

AXIS_TEST_SLSKD_NAME=
AXIS_TEST_SLSKD_NETWORK=
AXIS_TEST_SLSKD_CONTROLLER=
AXIS_TEST_SLSKD_DIR=
# shellcheck disable=SC1090
. "$state"

case $AXIS_TEST_SLSKD_NAME in
axis-slskd-test-*) podman rm -f "$AXIS_TEST_SLSKD_NAME" >/dev/null 2>&1 ;;
esac
case $AXIS_TEST_SLSKD_CONTROLLER in
axis-slskd-test-controller-*) podman rm -f "$AXIS_TEST_SLSKD_CONTROLLER" >/dev/null 2>&1 ;;
esac
case $AXIS_TEST_SLSKD_NETWORK in
axis-slskd-test-net-*) podman network rm "$AXIS_TEST_SLSKD_NETWORK" >/dev/null 2>&1 ;;
esac
[ -z "${AXIS_TEST_SLSKD_KEEP:-}" ] || exit 0
case $AXIS_TEST_SLSKD_DIR in
*/axis-slskd-test-dir.*) rm -rf -- "$AXIS_TEST_SLSKD_DIR" ;;
esac
rm -f -- "$state"
exit 0
