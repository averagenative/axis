#!/bin/sh
# axis-demo-shots.sh - the demo instance and its screenshots, in one go
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/tools/axis-demo-shots.sh OUTDIR [SCENE] [SCREENSHOT-OPTION...]
#
# Run from the top of the repository after building the tests' tools
# (`make build/gcc-release/tests/tools/axis-demo`, or any `make test`).
# Starts a throwaway PostgreSQL (tests/with-postgres.sh), the demo instance
# of tests/tools/axis-demo.c with SCENE (full, the default; empty; setup) on
# 127.0.0.1 at a random port above 20000, and headless Chrome through
# tests/tools/axis-screenshots.py, which logs in and captures every page the
# demo lists at 390x844 and 1440x900 into OUTDIR, with report.txt saying
# which pages scroll sideways on a phone.  Everything it started is stopped
# at the end.  Further options go to axis-screenshots.py (for example
# `--only title-lantern,series-harbour` or `--widths phone`).
#
# Where the kernel lets a user make a user and mount namespace (`unshare
# --user --map-root-user --mount`), the demo and Chrome run in one of their
# own, in which:
#   /tmp          is OUTDIR/.root/tmp: every scratch file, Chrome's profile
#                 among them, is in OUTDIR and removed at the end
#   /media        is OUTDIR/.root/media: the demo's disks are /media/disk1,
#                 /media/disk2 and /media/disk3, so the pages show those paths
#   /media/disk4  an empty memory filesystem, a disk not added yet, for the
#                 page that looks at a directory before adding it
#   /etc/hosts    names `traefik` (172.20.0.9), the reverse proxy the demo
#                 trusts, so that the page Reverse proxies resolves it
# Nothing outside the namespace sees these.  Without the namespace the demo
# runs as before, in TMPDIR, with scratch paths on its pages.
#
#   AXIS_DEMO   the demo program (default build/gcc-release/tests/tools/axis-demo)
#   AXIS_DEMO_ATTENTION   made-up notices for the bell in the header and the
#               page "Needs attention" (the demo's --attention; default 0).
#               With `--widths phone360,phone,tablet768,wide1024,wide1280 --only
#               dashboard` the report says where each part of the header is at
#               each width, for 0, 3 and 140 (a bell that reads "99+").
#   AXIS_DEMO_NO_NAMESPACE=1   do not make the namespace

set -u

if [ "${1:-}" = "--inside" ]; then
	# Under tests/with-postgres.sh (and in the namespace, when there is
	# one): the demo, then the screenshots.
	shift
	out=$1
	scene=$2
	media=$3
	shift 3
	demo=${AXIS_DEMO:-build/gcc-release/tests/tools/axis-demo}
	port=$((20001 + $(od -An -N2 -tu2 /dev/urandom | tr -d ' ') % 40000))
	ready="$out/demo-ready.txt"
	pages="$out/demo-pages.txt"
	rm -f "$ready"
	if [ -n "$media" ]; then
		"$demo" --port "$port" --scene "$scene" --attention "${AXIS_DEMO_ATTENTION:-0}" --ready-file "$ready" \
			--pages-file "$pages" --media "$media" --trusted-proxies traefik >"$out/demo.log" 2>&1 &
	else
		"$demo" --port "$port" --scene "$scene" --attention "${AXIS_DEMO_ATTENTION:-0}" --ready-file "$ready" \
			--pages-file "$pages" >"$out/demo.log" 2>&1 &
	fi
	pid=$!
	trap 'kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null' EXIT
	i=0
	while [ ! -s "$ready" ]; do
		if ! kill -0 "$pid" 2>/dev/null; then
			echo "axis-demo-shots: the demo stopped; see $out/demo.log" >&2
			exit 1
		fi
		i=$((i + 1))
		if [ $i -gt 600 ]; then
			echo "axis-demo-shots: the demo did not serve within 120 s; see $out/demo.log" >&2
			exit 1
		fi
		sleep 0.2
	done
	url=$(sed -n 's/^url=//p' "$ready")
	if [ "$scene" = setup ]; then
		python3 -I tests/tools/axis-screenshots.py --base "$url" --pages "$pages" --out "$out" "$@"
	else
		python3 -I tests/tools/axis-screenshots.py --base "$url" --user admin --password demo-admin-password \
			--pages "$pages" --out "$out" "$@"
	fi
	status=$?
	kill "$pid" 2>/dev/null
	wait "$pid" 2>/dev/null
	trap - EXIT
	exit $status
fi

if [ "${1:-}" = "--namespace" ]; then
	# In a new user and mount namespace, as its root: the mounts above,
	# then the demo and the screenshots with OUTDIR seen at /mnt.
	shift
	out=$1
	scene=$2
	shift 2
	# OUTDIR first: it may itself be below /tmp.
	mount --bind "$out" /mnt || exit 1
	mount --bind /mnt/.root/tmp /tmp || exit 1
	mount --bind /mnt/.root/media /media || exit 1
	mount -t tmpfs -o size=4t,mode=0755 disk4 /media/disk4 || exit 1
	mount --bind /mnt/.root/hosts /etc/hosts || exit 1
	export TMPDIR=/tmp HOME=/tmp
	exec sh "$0" --inside /mnt "$scene" /media "$@"
fi

if [ $# -lt 1 ]; then
	echo "usage: $0 OUTDIR [full|empty|setup] [SCREENSHOT-OPTION...]" >&2
	exit 2
fi
out=$1
shift
scene=full
case "${1:-}" in
full|empty|setup)
	scene=$1
	shift
	;;
esac
mkdir -p "$out" || exit 1
out=$(cd "$out" && pwd) || exit 1

if [ "${AXIS_DEMO_NO_NAMESPACE:-}" != 1 ] && unshare --user --map-root-user --mount true 2>/dev/null; then
	root="$out/.root"
	rm -rf "$root"
	mkdir -p "$root/tmp" "$root/media/disk4" || exit 1
	printf '127.0.0.1 localhost\n::1 localhost\n172.20.0.9 traefik\n' >"$root/hosts" || exit 1
	tests/with-postgres.sh unshare --user --map-root-user --mount sh "$0" --namespace "$out" "$scene" "$@"
	status=$?
	rm -rf "$root"
	exit $status
fi
echo "axis-demo-shots: no user namespace here; the demo runs in TMPDIR, and its pages show scratch paths" >&2
exec tests/with-postgres.sh sh "$0" --inside "$out" "$scene" "" "$@"
