#!/bin/sh
# check-fix-tags-on-disk.sh - what tests/fix-tags-on-disk.sh says of a disk,
# on made-up test programs
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/check-fix-tags-on-disk.sh   (`make check-fix-tags-on-disk`)
#
# A person switches Fix tags on after that script said that a disk is good, so
# it must not say so when a test failed, was skipped, or did not run at all.
# The programs and the podman here are made up: nothing is built or started.
# Run from the top of the source tree.

set -u

work=$(mktemp -d) || exit 2
trap 'rm -rf "$work"' EXIT
mkdir "$work/bin" "$work/programs" "$work/disk"
failures=0

# What tests/with-postgres.sh asks of podman.
cat >"$work/bin/podman" <<'STUB'
#!/bin/sh
case $1 in
port) echo 127.0.0.1:1 ;;
inspect) echo true ;;
esac
STUB
# A program that says what the file beside it holds.  A test that needs the
# database is skipped as the real ones are.
cat >"$work/programs/test-volume-write" <<'STUB'
#!/bin/sh
skip=
[ "${AXIS_SKIP_DB_TESTS:-}" != 1 ] || skip=' # SKIP AXIS_SKIP_DB_TESTS=1'
sed "s/@/$skip/" "$0.says"
exit "$(cat "$0.exits")"
STUB
programs='test-volume-write test-music-fix-write test-music-fix-release test-music-fix-undo test-music-move-run'
for program in test-music-fix-write test-music-fix-release test-music-fix-undo test-music-move-run; do
	cp "$work/programs/test-volume-write" "$work/programs/$program"
done
chmod +x "$work/bin/podman" "$work"/programs/*

# says WANT WHAT LINES EXIT: with the LINES and EXIT of the program $of, and
# each other one well, the script passes (WANT 0) or fails (1).
says() {
	for program in $programs; do
		printf 'ok 1 /storage/lease/open@\n' >"$work/programs/$program.says"
		echo 0 >"$work/programs/$program.exits"
	done
	printf "$3" >"$work/programs/$of.says"
	echo "$4" >"$work/programs/$of.exits"
	env PATH="$work/bin:$PATH" AXIS_TEST_PROGRAMS="$work/programs" ${with:-} \
		sh tests/fix-tags-on-disk.sh "$work/disk" >"$work/out" 2>&1
	got=$?
	last=$(tail -n 1 "$work/out")
	case $last in
	*'NOT every test'*) said=1 ;;
	*'every test'*) said=0 ;;
	*) said='nothing' ;;
	esac
	if [ "$got" != "$1" ] || [ "$said" != "$1" ]; then
		echo "check-fix-tags-on-disk: $2: exit status $got, and it said: $last" >&2
		failures=$((failures + 1))
	fi
}

with=
of=test-music-fix-write
says 0 'every test passed' 'ok 1 /music/fix/written@\nok 2 /music/fix/no-exchange@\n' 0
says 0 'a skip that says nothing of the disk' 'ok 1 /music/fix/written@\nok 2 /music/fix/selinux-label # SKIP no label\n' 0
says 1 'a test failed' 'ok 1 /music/fix/written@\nnot ok 2 /music/fix/no-exchange - failed\n' 1
says 1 'a program that failed and does not say why' 'ok 1 /music/fix/written@\n' 1
says 1 'a test of the write skipped' 'ok 1 /music/fix/rows-kept@\nok 2 /music/fix/written # SKIP no lease here\n' 0
says 1 'only what may be skipped' 'ok 1 /music/fix/selinux-label # SKIP no label\n' 0
says 1 'no test' '' 0
# The last program's word counts too, and so does the first one's.
for of in $programs; do
	says 1 "a test of $of failed" 'ok 1 /music/fix/release-pass@\nnot ok 2 /music/fix/room-comes-back - failed\n' 1
	says 1 "a test of $of skipped" 'ok 1 /music/fix/release-pass@\nok 2 /music/fix/room-comes-back # SKIP no lease\n' 0
done
of=test-music-fix-write
# The setting that skips the tests of the database elsewhere is not heard.
with=AXIS_SKIP_DB_TESTS=1
says 0 'with the tests of the database off' 'ok 1 /music/fix/written@\n' 0

[ $failures = 0 ] || exit 1
echo "check-fix-tags-on-disk: every case as it must be"
