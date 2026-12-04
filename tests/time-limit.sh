#!/bin/sh
# time-limit.sh - run a test program, and stop it when it runs past its limit
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/time-limit.sh TIMES PROGRAM [ARG...]
#        tests/time-limit.sh --seconds TIMES PROGRAM
#
# Runs PROGRAM, and stops it when it runs longer than its limit, so that a
# test program that hangs fails by its name instead of holding `make check`
# (and the job that runs it) until something else gives up.  Exits with
# PROGRAM's status, or 124 when it was stopped at its limit.
#
# The limit is the larger of ten minutes and twice the program's time in
# TIMES: how long each program took on a GitHub runner
# (tests/test-times.txt, read as tests/shard.sh reads it; a program it does
# not name gets the ten minutes).  Twice, because the runs of one day differ
# by a third at most, and twice the longest program (tests/test-conversion.c,
# 14 minutes) still ends within the 45 minutes of a shard's job.  The times
# are a runner's, slower than a developer's machine, so the limit is looser
# there, never tighter.  (AXIS_TEST_TIME_SLACK does not scale it: that
# stretches targets written for a developer's machine to a runner, and these
# times are a runner's already.)
#
# At the limit, PROGRAM gets SIGTERM, and so does everything it started that
# is still in its process group (timeout(1) gives it a group of its own);
# what is left GRACE seconds later gets SIGKILL.  A helper that leaves the
# group (ffprobe under axis-probe-run.c, the built-in worker) ends with its
# parent (PR_SET_PDEATHSIG).  The line saying so goes to standard error, so
# that it ends the program's log.  The KILL never reaches what started this
# script: tests/with-postgres.sh still removes its container at the end.
#
# A SIGINT, SIGTERM or SIGHUP this script gets (Ctrl-C on `make check`, a
# cancelled job) is passed on to PROGRAM as SIGTERM: its group is not the
# terminal's, so it would get none itself.
#
# --seconds: prints PROGRAM's limit in seconds (0: none), and runs nothing.
#
#   AXIS_TEST_TIME_LIMIT=N   every program's limit is N seconds; 0: no limit
#                            (to run one under a debugger, say)
#   AXIS_TEST_TIME_GRACE=N   seconds between SIGTERM and SIGKILL (30)
#
# Needs timeout(1) (GNU coreutils', or a BSD's): without it PROGRAM runs
# with no limit, and a line says so.  `make check-time-limit` checks this
# script with made-up programs (tests/check-time-limit.sh).

set -u
LC_ALL=C
export LC_ALL

FLOOR_SECONDS=600
FACTOR=2

usage() {
	echo "usage: $0 TIMES PROGRAM [ARG...] | $0 --seconds TIMES PROGRAM" >&2
	exit 2
}

# A whole number from 0.
whole() {
	case $1 in
		''|*[!0-9]*) return 1 ;;
	esac
	[ "${#1}" -le 6 ]
}

# limit TIMES PROGRAM: sets $limit (seconds, 0 for none) and $why.
limit() {
	if [ -n "${AXIS_TEST_TIME_LIMIT:-}" ]; then
		if ! whole "$AXIS_TEST_TIME_LIMIT"; then
			echo "$0: AXIS_TEST_TIME_LIMIT must be a number of seconds: '$AXIS_TEST_TIME_LIMIT'" >&2
			exit 2
		fi
		limit=$((AXIS_TEST_TIME_LIMIT + 0))
		why="AXIS_TEST_TIME_LIMIT"
		return
	fi
	name=${2##*/}
	recorded=$(awk -v name="$name" '
		/^[ \t]*(#|$)/ { next }
		$1 == name && $2 ~ /^[0-9]+$/ { seconds = $2 + 0 }
		END { if (seconds != "") print seconds }' "$1" 2>/dev/null)
	if [ -z "$recorded" ]; then
		limit=$FLOOR_SECONDS
		why="the least any program gets; $1 has no time for it"
	elif [ $((FACTOR * recorded)) -gt $FLOOR_SECONDS ]; then
		limit=$((FACTOR * recorded))
		why="twice its $recorded s in $1"
	else
		limit=$FLOOR_SECONDS
		why="the least any program gets; it takes $recorded s in $1"
	fi
}

if [ "${1:-}" = --seconds ]; then
	[ $# -eq 3 ] || usage
	limit "$2" "$3"
	echo "$limit"
	exit 0
fi

[ $# -ge 2 ] || usage
times=$1
shift
limit "$times" "$1"

grace=${AXIS_TEST_TIME_GRACE:-30}
if ! whole "$grace" || [ "$grace" -eq 0 ]; then
	echo "$0: AXIS_TEST_TIME_GRACE must be a number of seconds from 1: '$grace'" >&2
	exit 2
fi

if [ "$limit" -eq 0 ]; then
	exec "$@"
fi
if ! command -v timeout >/dev/null 2>&1; then
	echo "time-limit: timeout(1) is not installed: $1 runs with no time limit" >&2
	exec "$@"
fi

began=$(date +%s)
# In the background, so that a signal reaches the trap while it runs.
timeout -k "$grace" "$limit" "$@" &
pid=$!
trap 'kill -TERM "$pid" 2>/dev/null' INT TERM HUP
wait "$pid"
status=$?
# A signal caught ends the wait early (with a status above 128): wait on
# until the program has ended.
while kill -0 "$pid" 2>/dev/null; do
	wait "$pid"
	status=$?
done
trap - INT TERM HUP
took=$(($(date +%s) - began))

# timeout(1) exits 124 when the program ended on the SIGTERM, and dies of
# its own SIGKILL (137) when it took that; either is the limit only when
# the limit has passed.
if { [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; } && [ "$took" -ge "$limit" ]; then
	echo "time-limit: stopped $1 after $took s: it ran past its time limit of $limit s ($why)" >&2
	exit 124
fi
exit "$status"
