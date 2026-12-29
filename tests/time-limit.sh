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
# by a third at most (a few programs by more, which is why one near its limit
# is warned of, tests/run-parallel.sh).  The shard job's timeout stays above
# the largest limit (tests/check-time-limit.sh).  The times
# are a runner's, slower than a developer's machine, so the limit is looser
# there, never tighter.  (AXIS_TEST_TIME_SLACK does not scale it: that
# stretches targets written for a developer's machine to a runner, and these
# times are a runner's already.)
#
# PROGRAM runs in a session and process group of its own (setsid(1)), and
# everything it starts is in that group unless it leaves it.  At the limit
# the group gets SIGTERM, and what is left of it GRACE seconds later gets
# SIGKILL; a helper that left the group (ffprobe under axis-probe-run.c, the
# built-in worker) ends with its parent (PR_SET_PDEATHSIG).  The line saying
# so goes to standard error, so that it ends the program's log.  Nothing
# outside the group is signalled: tests/with-postgres.sh, which started
# this script, still removes its container at the end.
#
# timeout(1) is not used, because its makers differ where this matters:
# uutils' (0.10, Ubuntu 26.04's timeout) sends its SIGKILL to the program
# alone, so a child that ignores SIGTERM outlives the limit, and it exits
# 124, as if at its limit, when it is itself sent SIGTERM (GNU's kills the
# group, and exits 143).  A watcher of this script's own signals the group
# instead.
#
# A SIGINT, SIGTERM or SIGHUP this script gets (Ctrl-C on `make check`, a
# cancelled job) is passed on to the group as SIGTERM, then SIGKILL after
# the grace, as at the limit: the group is not the terminal's, so it would
# get none itself.  PROGRAM's status is then returned as it is.
#
# --seconds: prints PROGRAM's limit in seconds (0: none), and runs nothing.
#
#   AXIS_TEST_TIME_LIMIT=N   every program's limit is N seconds; 0: no limit
#                            (to run one under a debugger, say)
#   AXIS_TEST_TIME_GRACE=N   seconds between SIGTERM and SIGKILL (30)
#
# Needs setsid(1) (util-linux's or BusyBox's): without it PROGRAM runs with
# no limit, and a line says so.  `make check-time-limit` checks this script
# with made-up programs (tests/check-time-limit.sh).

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
if ! command -v setsid >/dev/null 2>&1; then
	echo "time-limit: setsid(1) is not installed: $1 runs with no time limit" >&2
	exec "$@"
fi

# watch DEADLINE MARK: in the background, until DEADLINE (seconds since the
# epoch) or the end of PROGRAM, whichever comes first.  At DEADLINE, with
# the group still there: MARK (if not empty) is made, the group gets
# SIGTERM, and what is left of it after the grace SIGKILL.
watch() {
	while [ "$(date +%s)" -lt "$1" ]; do
		kill -s 0 "$pid" 2>/dev/null || exit 0
		sleep 1
	done
	kill -s 0 -- -"$pid" 2>/dev/null || exit 0
	if [ -n "$2" ]; then
		: >"$2"
	fi
	kill -s TERM -- -"$pid" 2>/dev/null
	waited=0
	while [ "$waited" -lt "$grace" ] && kill -s 0 -- -"$pid" 2>/dev/null; do
		sleep 1
		waited=$((waited + 1))
	done
	kill -s KILL -- -"$pid" 2>/dev/null
	exit 0
}

# A signal: the limit's watcher gives way to one that ends the group now.
stop() {
	interrupted=1
	kill "$watcher" 2>/dev/null
	wait "$watcher" 2>/dev/null
	watch 0 "" </dev/null >/dev/null 2>&1 &
	watcher=$!
}

# A program started in the background ignores SIGINT and SIGQUIT (the shell
# sees to it, and dash cannot undo it): env(1) gives it back their default
# actions, as a program started in the foreground has them.  (GNU's env has
# had --default-signal since 8.31, uutils' has it; BusyBox's has not.)
default=
if env --default-signal=INT,QUIT true 2>/dev/null; then
	default="env --default-signal=INT,QUIT"
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/axis-time-limit.XXXXXX") || exit 2
mark=$work/stopped
interrupted=
began=$(date +%s)
# A child of this script is not a group leader, so setsid(1) does not fork,
# and env execs: $! is PROGRAM's own number, and that of its session and
# group.
# shellcheck disable=SC2086
setsid $default "$@" &
pid=$!
# The watcher's output is not the program's: it must not hold a pipe open.
watch $((began + limit)) "$mark" </dev/null >/dev/null 2>&1 &
watcher=$!
trap stop INT TERM HUP
# (2>/dev/null: bash's word that a job was killed, not the program's.)
wait "$pid" 2>/dev/null
status=$?
# A signal caught ends the wait early (with a status above 128): wait on
# until the program has ended.
while kill -s 0 "$pid" 2>/dev/null; do
	wait "$pid" 2>/dev/null
	status=$?
done
trap - INT TERM HUP
if [ -e "$mark" ] || [ -n "$interrupted" ]; then
	# Ending the group: the watcher returns when it is empty, at most the
	# grace after the SIGTERM.
	wait "$watcher" 2>/dev/null
else
	kill "$watcher" 2>/dev/null
	wait "$watcher" 2>/dev/null
fi
took=$(($(date +%s) - began))

if [ -e "$mark" ]; then
	rm -rf "$work"
	echo "time-limit: stopped $1 after $took s: it ran past its time limit of $limit s ($why)" >&2
	exit 124
fi
rm -rf "$work"
exit "$status"
