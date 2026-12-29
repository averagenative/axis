#!/bin/sh
# run-parallel.sh - run programs several at a time, each with a log of its own
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/run-parallel.sh JOBS LOGDIR LABEL [--with SCRIPT]
#                              [--limit TIMES] ITEM... [--serial ITEM...]
#
# Runs every ITEM (a program; with --with, `sh SCRIPT ITEM`), JOBS at a
# time, then the ITEMs after --serial one at a time, on their own.  What an
# ITEM writes goes to LOGDIR/<its file name>.log, and the terminal gets one
# line when it ends:
#
#   <LABEL>  <ITEM> (<seconds> s)          it passed
#   FAIL     <ITEM> (<seconds> s, status <N>)
#
# With --limit, each ITEM runs under tests/time-limit.sh TIMES, which stops
# it (and what it started) when it runs past its time limit: the larger of
# ten minutes and twice its time in TIMES (tests/test-times.txt).  One that
# was stopped fails at once, with the end of its log:
#
#   FAIL     <ITEM> (<seconds> s, stopped at its time limit); the end of its log, <LOG>:
#       | <its last 30 lines, the last of them saying what the limit was>
#
# One that passed but took more than 80% of its limit gets a second line, so
# that a limit that has grown tight is seen before a run fails on it:
#
#   WARN    <ITEM> (<seconds> s, <N>% of its time limit of <L> s); raise line <M> of <TIMES>
#
# On GitHub (GITHUB_STEP_SUMMARY set) the end of the run also lists them in
# the job's summary and names each in a ::warning:: annotation.  It never
# fails the run.
#
# Every ITEM is run, whatever the others did.  At the end come the whole
# log of each one that failed, the ten that took longest, and the names of
# those that failed.  Exits 0 when all passed, else 1.
#
# An ITEM that has not ended yet has a .log in LOGDIR and no .status: that
# is where to look when the run stands still.
#
# `make test` (with --limit) and `make fuzz` call this (TEST_JOBS,
# FUZZ_JOBS).  It needs an xargs with -P, which GNU's and the BSDs' have;
# nothing else beyond POSIX sh (and setsid(1) for --limit, without which
# the ITEMs run with no limit).

set -u

usage() {
	echo "usage: $0 JOBS LOGDIR LABEL [--with SCRIPT] [--limit TIMES] ITEM... [--serial ITEM...]" >&2
	exit 2
}

# advice TIMES LINE: what to change for a program near its limit.
advice() {
	if [ "$2" -gt 0 ]; then
		echo "raise line $2 of $1"
	else
		echo "add a line for it to $1"
	fi
}

# near LOGDIR TIMES ITEM SECONDS: for an ITEM that passed, says when it took
# more than 80% of its limit, and leaves LOGDIR/<name>.near, "<seconds>
# <limit> <percent> <line of TIMES, or 0> <name>", for the end of the run.
near() {
	allowed=$(sh "$(dirname "$0")/time-limit.sh" --seconds "$2" "$3") || return 0
	[ "$allowed" -gt 0 ] && [ $(($4 * 100)) -gt $((allowed * 80)) ] || return 0
	name=${3##*/}
	percent=$(($4 * 100 / allowed))
	number=$(awk -v name="$name" '$1 == name && $2 ~ /^[0-9]+$/ { n = NR } END { print n + 0 }' "$2")
	echo "$4 $allowed $percent $number $name" >"$1/$name.near"
	printf '  %-7s %s (%s s, %s%% of its time limit of %s s); %s\n' WARN "$3" "$4" "$percent" "$allowed" \
		"$(advice "$2" "$number")"
}

# One ITEM: called by xargs below, never by hand.  Always exits 0, so that
# xargs goes on to the rest; the status is in the .status file.
if [ "${1:-}" = --one ]; then
	[ $# -eq 6 ] || usage
	logdir=$2
	label=$3
	with=$4
	limit=$5
	item=$6
	name=${item##*/}
	log=$logdir/$name.log
	set -- "$item"
	if [ "$with" != - ]; then
		set -- sh "$with" "$item"
	fi
	if [ "$limit" != - ]; then
		set -- sh "$(dirname "$0")/time-limit.sh" "$limit" "$@"
	fi
	start=$(date +%s)
	"$@" >"$log" 2>&1
	status=$?
	seconds=$(($(date +%s) - start))
	echo "$status $seconds $item" >"$logdir/$name.status"
	if [ $status -eq 0 ]; then
		printf '  %-7s %s (%s s)\n' "$label" "$item" "$seconds"
		if [ "$limit" != - ]; then
			near "$logdir" "$limit" "$item" "$seconds"
		fi
	elif [ "$limit" != - ] && [ $status -eq 124 ]; then
		# One printf, so that the lines of others do not come between.
		printf '  %-7s %s (%s s, stopped at its time limit); the end of its log, %s:\n%s\n' FAIL "$item" \
			"$seconds" "$log" "$(tail -n 30 "$log" | sed 's/^/      | /')"
	else
		printf '  %-7s %s (%s s, status %s)\n' FAIL "$item" "$seconds" "$status"
	fi
	exit 0
fi

[ $# -ge 3 ] || usage
jobs=$1
logdir=$2
label=$3
shift 3

case $jobs in
	''|*[!0-9]*|0) echo "$0: JOBS must be a number from 1: '$jobs'" >&2; exit 2 ;;
esac

with=-
if [ "${1:-}" = --with ]; then
	[ $# -ge 2 ] || usage
	with=$2
	shift 2
fi
limit=-
if [ "${1:-}" = --limit ]; then
	[ $# -ge 2 ] || usage
	limit=$2
	shift 2
fi

mkdir -p "$logdir" || exit 1
rm -f "$logdir"/*.log "$logdir"/*.status "$logdir"/*.near "$logdir"/parallel.list "$logdir"/serial.list

: >"$logdir/parallel.list"
: >"$logdir/serial.list"
list=$logdir/parallel.list
for item in "$@"; do
	if [ "$item" = --serial ]; then
		list=$logdir/serial.list
		continue
	fi
	echo "$item" >>"$list"
done

began=$(date +%s)

# (An xargs given nothing still runs its command once: hence the tests.)
if [ -s "$logdir/parallel.list" ]; then
	xargs -n 1 -P "$jobs" sh "$0" --one "$logdir" "$label" "$with" "$limit" <"$logdir/parallel.list"
fi
if [ -s "$logdir/serial.list" ]; then
	echo "  The rest run one at a time:"
	xargs -n 1 -P 1 sh "$0" --one "$logdir" "$label" "$with" "$limit" <"$logdir/serial.list"
fi

took=$(($(date +%s) - began))

# What each one did.  One that left no .status never ended (xargs was
# stopped, or could not start it): it counts as failed.
total=0
failed=
for item in $(cat "$logdir/parallel.list" "$logdir/serial.list"); do
	name=${item##*/}
	total=$((total + 1))
	status=
	if [ -f "$logdir/$name.status" ]; then
		read -r status seconds path <"$logdir/$name.status"
	fi
	if [ "$status" != 0 ]; then
		failed="$failed $item"
		how="status ${status:-none: it did not end}"
		if [ "$limit" != - ] && [ "$status" = 124 ]; then
			how="status 124: stopped at its time limit"
		fi
		echo
		echo "==== $item failed ($how); its log, $logdir/$name.log:"
		if [ -f "$logdir/$name.log" ]; then
			cat "$logdir/$name.log"
		fi
		echo "==== end of $item"
	fi
done

# On GitHub: the programs near their limit, where a person sees them on the
# run's own page.
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
	heading=
	for near_file in "$logdir"/*.near; do
		[ -f "$near_file" ] || continue
		read -r seconds allowed percent number name <"$near_file"
		if [ -z "$heading" ]; then
			heading=1
			printf '### Tests near their time limit\n\n' >>"$GITHUB_STEP_SUMMARY"
		fi
		what="$seconds s of its time limit of $allowed s ($percent%); $(advice "$limit" "$number")"
		printf -- '- %s: %s\n' "$name" "$what" >>"$GITHUB_STEP_SUMMARY"
		where="file=$limit"
		if [ "$number" -gt 0 ]; then
			where="$where,line=$number"
		fi
		# (%25: a percent sign, in a workflow command.)
		printf '::warning %s,title=Test near its time limit::%s passed in %s\n' "$where" "$name" \
			"$(printf '%s' "$what" | sed 's/%/%25/g')"
	done
fi

echo
echo "The ten that took longest (seconds):"
cat "$logdir"/*.status 2>/dev/null | sort -k 2,2nr | head -n 10 | while read -r status seconds path; do
	printf '  %5s  %s\n' "$seconds" "$path"
done

if [ -n "$failed" ]; then
	echo
	echo "Failed:"
	for item in $failed; do
		echo "  $item"
	done
	echo "$total run, $jobs at a time, in $took s; the logs are in $logdir"
	exit 1
fi

echo "$total run, $jobs at a time, in $took s; the logs are in $logdir"
exit 0
