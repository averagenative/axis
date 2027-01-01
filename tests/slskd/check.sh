#!/bin/sh
# check.sh - run the live slskd check
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/slskd/check.sh PROGRAM
#
# PROGRAM, the live check (tests/slskd/test-slskd-live.c), is run against each
# version of slskd that Axis takes as known, each as a person runs it, under a
# path of its own, and as a relay agent: six containers, one after another,
# none of which can reach the Soulseek network (up.sh).

set -eu

if [ $# -ne 1 ]; then
	echo "usage: $0 PROGRAM" >&2
	exit 2
fi
here=$(dirname "$0")
for version in 0.26.0 0.26.2; do
	for mode in plain base-path relay-agent; do
		sh "$here/with-slskd.sh" "$version" "$mode" "$1"
	done
done
