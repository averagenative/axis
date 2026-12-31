#!/bin/sh
# fix-tags-on-disk.sh - the write of Fix tags, and the moves of Rename albums, on
# a disk of your choice
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/fix-tags-on-disk.sh FOLDER
#
# Runs, with every file in FOLDER, the tests of the read lease, of the
# exchange of two names, of the write of one album with each crash of it, of
# the release of the originals that it kept, of the undo that puts them back, and
# of an album's files and folders moved to other names, with a crash at each step,
# and back (tests/fix-tags-on-disk.md).  Each test makes a folder of its own in FOLDER
# with made-up files and removes it.  Nothing outside FOLDER is written, but
# for the build and a throwaway PostgreSQL in a container
# (tests/with-postgres.sh).
#
#   AXIS_TEST_PROGRAMS   the folder with the five built test programs; not
#                        set: they are built here

set -u

die() {
	echo "fix-tags-on-disk: $*" >&2
	exit 2
}

[ $# -eq 1 ] || die "usage: $0 FOLDER"
case $1 in
/*) ;;
*) die "give the folder's whole path, from /" ;;
esac
[ -d "$1" ] && [ ! -L "$1" ] || die "$1 is not a folder"
folder=$(cd "$1" && pwd -P) || exit 2
[ "$folder" != / ] || die "not the top of the system"
[ -z "$(ls -A "$folder")" ] || die "$folder is not empty: make an empty one on the disk that you want to check"
[ -w "$folder" ] || die "$folder cannot be written into by $(id -un)"
cd "$(dirname "$0")/.." || exit 2

programs=${AXIS_TEST_PROGRAMS:-}
if [ -z "$programs" ]; then
	make build/gcc-debug/tests/test-volume-write build/gcc-debug/tests/test-music-fix-write \
		build/gcc-debug/tests/test-music-fix-release build/gcc-debug/tests/test-music-fix-undo \
		build/gcc-debug/tests/test-music-move-run DEBUG=1 || exit 1
	programs=build/gcc-debug/tests
fi
for program in test-volume-write test-music-fix-write test-music-fix-release test-music-fix-undo test-music-move-run; do
	[ -x "$programs/$program" ] || die "no $program in $programs"
done

echo "fix-tags-on-disk: $folder, on $(stat -f -c %T "$folder") ($(df -P "$folder" | awk 'NR == 2 { print $1 }')), Linux $(uname -r)"
TMPDIR=$folder
AXIS_TEST_ON_DISK=1
export TMPDIR AXIS_TEST_ON_DISK
# (Either would have the tests skipped, or run with another's database.)
unset AXIS_SKIP_DB_TESTS AXIS_TEST_DATABASE_URL
status=0

# Runs the tests of a program with these arguments, shows what they say, and
# fails when a test fails, when none ran, or when one was skipped.  Three may
# be: they need something of the machine, and say nothing of the disk (another
# label of SELinux, another user's file, an overlay of one's own).
run() {
	{ sh tests/with-postgres.sh "$@"; echo "fix-tags-on-disk-status $?"; } | awk '
		$1 == "fix-tags-on-disk-status" { ended = $2; next }
		{ print; fflush() }
		$1 == "not" && $2 == "ok" { bad = 1; next }
		$1 == "ok" && !/# SKIP/ { ran++; next }
		$1 == "ok" {
			if ($3 ~ /\/(selinux-label|lease\/not-owner|lease\/overlay)$/) { may++; next }
			lost++
		}
		END {
			if (may) printf "fix-tags-on-disk: %d skipped, which this machine cannot run and which say nothing of the disk\n", may
			if (lost) printf "fix-tags-on-disk: %d of the tests that the disk needs did NOT run\n", lost
			if (!ran) print "fix-tags-on-disk: no test ran"
			exit (ended != 0 || bad || lost || !ran)
		}'
}
run "$programs/test-volume-write" -k -p /storage/lease -p /storage/write/swap-back \
	-p /storage/write/exchange-recycled -p /storage/write/retire-flush-result -p /storage/write/unlink-beside \
	-p /storage/write/unlink-recycled-beside -p /storage/write/written-temp -p /storage/write/move-folder \
	-p /storage/write/rename-noreplace-only || status=1
run "$programs/test-music-fix-write" -k || status=1
run "$programs/test-music-fix-release" -k || status=1
run "$programs/test-music-fix-undo" -k || status=1
run "$programs/test-music-move-run" -k || status=1
if [ -n "$(ls -A "$folder")" ]; then
	echo "fix-tags-on-disk: a test left files in $folder; look at them, and remove them yourself"
	status=1
fi
if [ $status = 0 ]; then
	echo "fix-tags-on-disk: every test that the disk needs ran, and passed"
else
	echo "fix-tags-on-disk: NOT every test ran and passed: leave Fix tags and Rename albums off for the music on this disk"
fi
exit $status
