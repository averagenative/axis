#!/bin/sh
# check-time-limit.sh - the time limit of the test programs, on made-up
# programs that sleep
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/check-time-limit.sh   (`make check-time-limit`)
#
#   - tests/time-limit.sh --seconds on a made-up list of times: twice a
#     program's time, at least ten minutes, and AXIS_TEST_TIME_LIMIT;
#   - a program that ends in time keeps its status and its output, and
#     nothing is left to hold its output open;
#   - a program has SIGINT's default action, as in the foreground;
#   - tests/run-parallel.sh --limit with limits of two seconds: a program
#     that sleeps is stopped with the child it started, one that ignores
#     SIGTERM is killed after the grace with its child (which ignores it
#     too), and each fails by its name, saying that it ran past its limit,
#     with the end of its log; one that ends in time passes, and without
#     --limit the runner is as it was;
#   - a program whose group ends on the SIGTERM is not held for the grace;
#   - a SIGTERM to tests/time-limit.sh stops the program and its child at
#     once, or after the grace if they ignore it, and is not taken for the
#     limit;
#   - with no setsid(1), a program runs with no limit, and a line says so;
#   - a program that passes after more than 80% of its limit is named on a
#     WARN line, and on GitHub in the job's summary and an annotation, and
#     the run still passes; one well within its limit is not;
#   - the shard job's timeout-minutes (.github/workflows/checks.yml) is ten
#     minutes or more above the largest limit tests/test-times.txt gives.
# The made-up programs are shell scripts, run by whatever sh is (dash on
# Ubuntu and Debian), under whatever timeout(1) is installed (uutils' on
# Ubuntu 26.04), which the limit does not use.  Run from the top of the
# source tree; needs no build.  About half a minute.

set -u

here=$(dirname "$0")
# (And not the summary of the GitHub job this runs in: the made-up programs
# must not be listed in it.)
unset AXIS_TEST_TIME_LIMIT AXIS_TEST_TIME_GRACE GITHUB_STEP_SUMMARY
failures=0
work=$(mktemp -d "${TMPDIR:-/tmp}/axis-check-time-limit.XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

fail() {
	echo "check-time-limit: $*" >&2
	failures=$((failures + 1))
}

# has FILE TEXT: FILE holds TEXT (a fixed string).
has() {
	grep -qF -- "$2" "$1"
}

# gone FILE: the process whose number FILE holds has ended.
gone() {
	[ -s "$1" ] && ! kill -0 "$(cat "$1")" 2>/dev/null
}

# ── The limits ───────────────────────────────────────────────────────

cat >"$work/times.txt" <<'EOF'
# made-up times
test-made-up-long 838

test-made-up-short 145
test-made-up-odd ten
EOF

# seconds WANT PROGRAM [VAR=VALUE]: the limit time-limit.sh gives PROGRAM.
seconds() {
	want=$1
	program=$2
	shift 2
	got=$(env "$@" sh "$here/time-limit.sh" --seconds "$work/times.txt" "build/made-up/tests/$program")
	[ "$got" = "$want" ] || fail "the limit of $program${1:+ with $1} is '$got', not $want"
}

seconds 1676 test-made-up-long
seconds 600 test-made-up-short
seconds 600 test-made-up-new
seconds 600 test-made-up-odd
seconds 7 test-made-up-long AXIS_TEST_TIME_LIMIT=7
seconds 0 test-made-up-long AXIS_TEST_TIME_LIMIT=0
if AXIS_TEST_TIME_LIMIT=soon sh "$here/time-limit.sh" --seconds "$work/times.txt" test-made-up-long \
	>/dev/null 2>&1; then
	fail "AXIS_TEST_TIME_LIMIT=soon was taken"
fi

# ── Made-up programs ─────────────────────────────────────────────────

mkdir "$work/bin" "$work/logs" "$work/plain"
# Ends at once, with what it was given to say and to exit with.
cat >"$work/bin/test-made-up-quick" <<'EOF'
#!/bin/sh
echo "the quick one ran"
exit "${MADE_UP_STATUS:-0}"
EOF
# Starts a child that sleeps, in its process group, and waits for it.
cat >"$work/bin/test-made-up-sleeper" <<EOF
#!/bin/sh
echo "the sleeper started"
sleep 120 &
echo \$! >"$work/sleeper.child"
wait
EOF
# The same, deaf to SIGTERM (and so is its child): only SIGKILL ends it.
cat >"$work/bin/test-made-up-stubborn" <<EOF
#!/bin/sh
trap '' TERM
echo "the stubborn one started"
sleep 120 &
echo \$! >"$work/stubborn.child"
wait
EOF
# Sends itself SIGINT, which ends it unless it ignores SIGINT.
cat >"$work/bin/test-made-up-interrupted" <<'EOF'
#!/bin/sh
kill -s INT $$
echo "it outlived its own SIGINT"
EOF
chmod +x "$work/bin/"*

# ── A program that ends in time ──────────────────────────────────────

# (The command substitution waits for every writer of its pipe: a watcher
# left behind with the output would hold it for the limit's 60 s.)
began=$(date +%s)
out=$(MADE_UP_STATUS=3 AXIS_TEST_TIME_LIMIT=60 sh "$here/time-limit.sh" "$work/times.txt" \
	"$work/bin/test-made-up-quick" 2>&1)
status=$?
took=$(($(date +%s) - began))
[ $status -eq 3 ] || fail "a program that exits 3 in time gave status $status"
[ "$out" = "the quick one ran" ] || fail "a program that ends in time said '$out'"
[ $took -le 5 ] || fail "a program that ends at once took $took s to return"

# Started in the background, a program would ignore SIGINT unless given its
# default back.
out=$(AXIS_TEST_TIME_LIMIT=60 sh "$here/time-limit.sh" "$work/times.txt" "$work/bin/test-made-up-interrupted" 2>&1)
status=$?
[ $status -eq 130 ] && [ -z "$out" ] ||
	fail "a program that sends itself SIGINT gave status $status and said '$out' (does it ignore SIGINT?)"

# ── Stopped at the limit, through tests/run-parallel.sh ──────────────

began=$(date +%s)
AXIS_TEST_TIME_LIMIT=2 AXIS_TEST_TIME_GRACE=2 sh "$here/run-parallel.sh" 3 "$work/logs" TEST \
	--limit "$work/times.txt" "$work/bin/test-made-up-sleeper" "$work/bin/test-made-up-stubborn" \
	"$work/bin/test-made-up-quick" >"$work/run.out" 2>&1
status=$?
took=$(($(date +%s) - began))
[ $status -eq 1 ] || fail "run-parallel.sh with two programs stopped gave status $status, not 1"
[ $took -le 15 ] || fail "run-parallel.sh took $took s with limits of 2 s and a grace of 2 s"
for name in sleeper stubborn; do
	program=$work/bin/test-made-up-$name
	has "$work/run.out" "  FAIL    $program (" ||
		fail "the $name is not named as failed"
	has "$work/run.out" "stopped at its time limit); the end of its log, $work/logs/test-made-up-$name.log:" ||
		fail "the $name's line does not say that it was stopped at its limit"
	has "$work/run.out" "| time-limit: stopped $program after " ||
		fail "the end of the $name's log is not shown, with the limit's line"
	has "$work/run.out" "==== $program failed (status 124: stopped at its time limit)" ||
		fail "the $name's whole log is not shown as stopped at its limit"
	has "$work/logs/test-made-up-$name.log" "it ran past its time limit of 2 s (AXIS_TEST_TIME_LIMIT)" ||
		fail "the $name's log does not end with its limit"
	gone "$work/$name.child" || fail "the $name's child is still running"
done
has "$work/run.out" "| the sleeper started" || fail "the sleeper's own output is not in the end of its log"
has "$work/run.out" "  TEST    $work/bin/test-made-up-quick (" || fail "the quick one is not shown as passed"
has "$work/run.out" "Failed:" || fail "run-parallel.sh does not list what failed"
sed -n '/^Failed:$/,$p' "$work/run.out" | grep -q "test-made-up-quick" && fail "the quick one is listed as failed"

# A group that ends on the SIGTERM: no waiting for the grace.
rm -f "$work/sleeper.child"
began=$(date +%s)
AXIS_TEST_TIME_LIMIT=1 AXIS_TEST_TIME_GRACE=30 sh "$here/time-limit.sh" "$work/times.txt" \
	"$work/bin/test-made-up-sleeper" >"$work/grace.out" 2>&1
status=$?
took=$(($(date +%s) - began))
[ $status -eq 124 ] || fail "a sleeper stopped at its limit gave status $status, not 124"
[ $took -le 8 ] || fail "a sleeper that ends on the SIGTERM took $took s with a limit of 1 s (the grace is 30)"
gone "$work/sleeper.child" || fail "the sleeper's child outlived its limit"

# Without --limit, as before: no time-limit.sh, a passed program passes.
sh "$here/run-parallel.sh" 2 "$work/plain" TEST "$work/bin/test-made-up-quick" >"$work/plain.out" 2>&1 ||
	fail "run-parallel.sh without --limit failed: $(cat "$work/plain.out")"
has "$work/plain/test-made-up-quick.log" "the quick one ran" || fail "without --limit, the log is not the program's"

# ── A signal is passed on ────────────────────────────────────────────

rm -f "$work/sleeper.child"
began=$(date +%s)
AXIS_TEST_TIME_LIMIT=60 sh "$here/time-limit.sh" "$work/times.txt" "$work/bin/test-made-up-sleeper" \
	>"$work/signal.out" 2>&1 &
limited=$!
i=0
while [ ! -s "$work/sleeper.child" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
kill -TERM "$limited"
wait "$limited"
status=$?
took=$(($(date +%s) - began))
[ $took -le 10 ] || fail "a SIGTERM to time-limit.sh took $took s to stop the program"
[ $status -ne 0 ] && [ $status -ne 124 ] || fail "a program stopped by a SIGTERM gave status $status"
gone "$work/sleeper.child" || fail "the sleeper's child outlived a SIGTERM to time-limit.sh"
has "$work/signal.out" "time limit" && fail "a SIGTERM was taken for the time limit"

# The same with a program that ignores SIGTERM, as its child does: both
# are killed after the grace.
rm -f "$work/stubborn.child"
began=$(date +%s)
AXIS_TEST_TIME_LIMIT=60 AXIS_TEST_TIME_GRACE=2 sh "$here/time-limit.sh" "$work/times.txt" \
	"$work/bin/test-made-up-stubborn" >"$work/signal.out" 2>&1 &
limited=$!
i=0
while [ ! -s "$work/stubborn.child" ] && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
kill -TERM "$limited"
wait "$limited"
status=$?
took=$(($(date +%s) - began))
[ $took -le 12 ] || fail "a SIGTERM to time-limit.sh took $took s to end a program deaf to it (the grace is 2 s)"
[ $status -ne 0 ] && [ $status -ne 124 ] || fail "a program killed after a SIGTERM gave status $status"
gone "$work/stubborn.child" || fail "the stubborn's child outlived a SIGTERM to time-limit.sh"

# ── Near the limit ───────────────────────────────────────────────────

# 17 s of a limit of 20 s: more than 80%, with some seconds to spare for a
# busy machine.
cat >"$work/bin/test-made-up-near" <<'EOF'
#!/bin/sh
sleep 17
EOF
chmod +x "$work/bin/test-made-up-near"
printf '# made-up times\ntest-made-up-near 9\n' >"$work/near-times.txt"
AXIS_TEST_TIME_LIMIT=20 GITHUB_STEP_SUMMARY="$work/summary.md" sh "$here/run-parallel.sh" 2 "$work/near" TEST \
	--limit "$work/near-times.txt" "$work/bin/test-made-up-near" "$work/bin/test-made-up-quick" \
	>"$work/near.out" 2>&1 || fail "a program near its limit failed the run: $(cat "$work/near.out")"
has "$work/near.out" "  WARN    $work/bin/test-made-up-near (" || fail "a program near its limit is not warned of"
has "$work/near.out" "% of its time limit of 20 s); raise line 2 of $work/near-times.txt" ||
	fail "the warning does not name the limit and the line to change"
has "$work/near.out" "::warning file=$work/near-times.txt,line=2,title=Test near its time limit::test-made-up-near passed in " ||
	fail "there is no annotation for a program near its limit"
has "$work/summary.md" "- test-made-up-near: " || fail "the job's summary does not list a program near its limit"
grep -q "test-made-up-quick.*time limit" "$work/near.out" "$work/summary.md" &&
	fail "a program well within its limit is warned of"
[ "$(grep -c '::warning' "$work/near.out")" -eq 1 ] || fail "there is not exactly one annotation"

# ── The shard job outlasts every program's limit ─────────────────────

# A job that ends first is cancelled by GitHub, which says little of why.
# Ten minutes above the limit: for the packages and the compile before it.
workflow=$here/../.github/workflows/checks.yml
minutes=$(awk '/^  [^ #]/ { job = $1 } job == "check-shard:" && $1 == "timeout-minutes:" { print $2; exit }' \
	"$workflow")
longest=$(awk '!/^[ \t]*(#|$)/ && $2 + 0 > max { max = $2 + 0; name = $1 } END { print name }' "$here/test-times.txt")
largest=$(sh "$here/time-limit.sh" --seconds "$here/test-times.txt" "$longest")
if [ -z "$minutes" ]; then
	fail "no timeout-minutes for the job check-shard in $workflow"
elif [ $((minutes * 60)) -lt $((largest + 600)) ]; then
	fail "$longest may run $largest s, and the job check-shard is cancelled after $minutes min:" \
		"raise its timeout-minutes in $workflow to $(((largest + 659) / 60)) or more"
fi

# ── No setsid(1) ─────────────────────────────────────────────────────

mkdir "$work/path"
for tool in awk date env; do
	where=$(command -v "$tool") || continue
	ln -s "$where" "$work/path/$tool"
done
out=$(PATH=$work/path /bin/sh "$here/time-limit.sh" "$work/times.txt" "$work/bin/test-made-up-quick" 2>&1)
status=$?
[ $status -eq 0 ] || fail "with no setsid(1), a program that passes gave status $status"
case $out in
	*"setsid(1) is not installed: $work/bin/test-made-up-quick runs with no time limit"*"the quick one ran"*) ;;
	*) fail "with no setsid(1): '$out'" ;;
esac

if [ $failures -gt 0 ]; then
	echo "check-time-limit: $failures failure(s)" >&2
	exit 1
fi
exit 0
