#!/bin/sh
# ci-packages.sh - the Ubuntu packages each job of the checks on GitHub installs
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/ci-packages.sh install JOB
#        sh tests/ci-packages.sh list JOB
#
# JOB is one of check-shard, check-without-tests, fuzz-targets, image and
# examples: the names of the jobs in .github/workflows/checks.yml, which
# calls this and holds no package list of its own.  `list` prints the
# packages, one line of the lean list (installed without the recommended
# packages) and one of the full list.  `install` runs `apt-get update` and
# installs both.
#
# The downloaded .deb files are kept in AXIS_CI_DEBS (default
# ~/.cache/axis-ci-debs), which the workflow caches between runs, keyed by
# the hash of this file: change a list here and the next run starts a new
# cache.  apt is told to use that folder as its archive, so with the cache
# restored it downloads nothing, or only the files that changed.  apt gets a
# few retries and a 30 second timeout for a silent connection, so a slow
# mirror fails the step in minutes, not in an hour.  The index is fetched
# every time (`apt-get update`): a cache of it would go stale.
#
# AXIS_CI_APT_GET and AXIS_CI_SUDO name the programs to run in place of
# apt-get and sudo (tests, and a machine where one is called otherwise).

set -eu

# The build stage of deploy/Containerfile (Debian's names are Ubuntu's).
BUILD="binutils ca-certificates gcc glib-networking libc6-dev libglib2.0-dev
libjson-glib-dev libpq-dev libsodium-dev libsoup-3.0-dev make patch pkg-config
zlib1g-dev"
# What the jobs that start containers need.
CONTAINERS="podman dbus-user-session curl openssl make iproute2 binutils"

# lists JOB: sets LEAN and FULL.
lists() {
	case $1 in
		check-shard)
			# No clang: the fuzz targets are compiled by
			# check-without-tests.
			LEAN="$BUILD ffmpeg python3 strace"
			FULL="podman" ;;
		check-without-tests)
			# make asks for every package of config.mk before it builds
			# anything, as in fuzz-targets; python3 for the checks of
			# the source.
			LEAN="$BUILD python3"
			FULL="clang" ;;
		fuzz-targets)
			# The fuzz targets need GLib alone, but make asks for every
			# package of config.mk before it builds anything.
			LEAN="$BUILD"
			FULL="clang" ;;
		image)
			# No compiler and no -dev package: the image is compiled
			# inside a container (config.mk, NO_HOST_BUILD_GOALS).  yq
			# is the runner's own.
			LEAN=""
			FULL="$CONTAINERS" ;;
		examples)
			LEAN=""
			FULL="$CONTAINERS pipx" ;;
		*)
			echo "ci-packages.sh: no such job: $1" >&2
			return 1 ;;
	esac
}

[ $# -eq 2 ] || { echo "usage: $0 install|list JOB" >&2; exit 2; }
action=$1
lists "$2" || exit 2
# One line each, without the line breaks of the lists above.
LEAN=$(echo $LEAN)
FULL=$(echo $FULL)

case $action in
	list)
		echo "$LEAN"
		echo "$FULL" ;;
	install)
		debs=${AXIS_CI_DEBS:-$HOME/.cache/axis-ci-debs}
		apt=${AXIS_CI_APT_GET:-apt-get}
		sudo=${AXIS_CI_SUDO-sudo}
		[ "$(id -u)" != 0 ] || sudo=
		mkdir -p "$debs/partial"
		# apt downloads as its own user (_apt) into partial/, and moves
		# the file into the folder as root; the cache action reads the
		# folder as the runner's user.
		$sudo chmod a+rwx "$debs/partial"
		# A failed step must say why in the log, not stall.
		opts="-o Dir::Cache::Archives=$debs -o APT::Keep-Downloaded-Packages=true -o Acquire::Retries=3 -o Acquire::http::Timeout=30 -o Acquire::https::Timeout=30"
		echo "ci-packages.sh: $(ls "$debs" | grep -c '\.deb$' || true) .deb files in $debs"
		# shellcheck disable=SC2086
		$sudo $apt $opts update
		if [ -n "$LEAN" ]; then
			# shellcheck disable=SC2086
			$sudo $apt $opts install -y --no-install-recommends $LEAN
		fi
		# shellcheck disable=SC2086
		$sudo $apt $opts install -y $FULL
		# Drop the files a newer version replaced, so a cache restored
		# from an older week does not grow without end.
		# shellcheck disable=SC2086
		$sudo $apt $opts autoclean ;;
	*)
		echo "usage: $0 install|list JOB" >&2
		exit 2 ;;
esac
