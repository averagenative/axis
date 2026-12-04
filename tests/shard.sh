#!/bin/sh
# shard.sh - which test programs one shard of `make test` runs
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/shard.sh K/N TIMES PROGRAM...
#        tests/shard.sh --check N TIMES PROGRAM...
#
# Splits the PROGRAMs into N shards that take about the same time, and
# prints the programs of shard K, one per line, the longest first.  The
# checks on GitHub run each shard on a machine of its own
# (`make check TEST_SHARD=K/N`, .github/workflows/checks.yml).
#
# TIMES is a file of lines "<program name> <seconds>": how long each program
# took on a GitHub runner (tests/test-times.txt).  A program that it does
# not name counts as DEFAULT_SECONDS (every program, when there is no such
# file); a name in it that is no program is ignored; an empty line or one
# that starts with '#' is a comment.  The file only balances the shards: a
# wrong or missing time makes one shard longer, and never leaves a program
# out.
#
# The split: from the longest program to the shortest (equal times in the
# order of their names), each goes to the shard with the least time so far
# (of equal ones, the lowest number).  So the same programs and times always
# give the same shards, every program is in exactly one of them, and a new
# program joins one without anyone naming it anywhere.
#
# --check N: that shards 1 to N together print every PROGRAM exactly once,
# and nothing else; exits 1, naming what is wrong, if not.  `make
# check-shards` runs it.

set -u
LC_ALL=C
export LC_ALL

DEFAULT_SECONDS=30

usage() {
	echo "usage: $0 K/N TIMES PROGRAM... | $0 --check N TIMES PROGRAM..." >&2
	exit 2
}

# A whole number from 1 to 999.
number() {
	case $1 in
		''|0*|*[!0-9]*) return 1 ;;
	esac
	[ "${#1}" -le 3 ]
}

# assign N TIMES PROGRAM...: "<shard> <program>" for every PROGRAM, from
# the longest to the shortest.
assign() {
	n=$1
	times=$2
	shift 2
	printf '%s\n' "$@" |
	awk -v times="$times" -v fallback="$DEFAULT_SECONDS" '
		BEGIN {
			while ((getline line < times) > 0) {
				if (line ~ /^[ \t]*(#|$)/)
					continue
				split(line, f, " ")
				if (f[2] ~ /^[0-9]+$/)
					seconds[f[1]] = f[2] + 0
			}
			close(times)
		}
		NF == 0 { next }
		{
			name = $0
			sub(/.*\//, "", name)
			print ((name in seconds) ? seconds[name] : fallback), $0
		}' |
	sort -k1,1nr -k2,2 |
	awk -v n="$n" '
		BEGIN { for (i = 1; i <= n; i++) total[i] = 0 }
		{
			k = 1
			for (i = 2; i <= n; i++)
				if (total[i] < total[k])
					k = i
			total[k] += $1
			print k, $2
		}'
}

# shard K N TIMES PROGRAM...: the programs of shard K of N.
shard() {
	k=$1
	shift
	assign "$@" | awk -v k="$k" '$1 == k { print $2 }'
}

[ $# -ge 2 ] || usage

if [ "$1" = --check ]; then
	[ $# -ge 3 ] || usage
	n=$2
	times=$3
	shift 3
	number "$n" || usage
	got=$(k=1; while [ "$k" -le "$n" ]; do shard "$k" "$n" "$times" "$@"; k=$((k + 1)); done)
	if [ "$(printf '%s\n' "$got" | sort)" = "$(printf '%s\n' "$@" | sort)" ]; then
		exit 0
	fi
	echo "$0: the $n shards do not run every test program exactly once:" >&2
	{
		printf 'program %s\n' "$@"
		printf '%s\n' "$got" | sed 's/^/shard /'
	} | awk -v n="$n" '
		$1 == "program" && NF == 2 { program[$2]++ }
		$1 == "shard" && NF == 2 { shard[$2]++ }
		END {
			for (p in program)
				if (shard[p] + 0 != 1)
					print "  " p ": in " (shard[p] + 0) " of the " n " shards"
			for (p in shard)
				if (!(p in program))
					print "  " p ": in a shard, and not a test program"
		}' | sort | head -n 20 >&2
	exit 1
fi

case $1 in
	*/*) ;;
	*) usage ;;
esac
k=${1%%/*}
n=${1#*/}
times=$2
shift 2
if ! number "$k" || ! number "$n" || [ "$k" -gt "$n" ]; then
	echo "$0: a shard is K/N, two whole numbers with 1 <= K <= N <= 999, such as 2/4: '$k/$n'" >&2
	exit 2
fi
shard "$k" "$n" "$times" "$@"
