#!/bin/sh
# up.sh - start a throwaway Navidrome server for the music tests
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/navidrome/up.sh STATEFILE
#
# Starts a Navidrome container on a podman (else docker) network that has
# no route out, published on 127.0.0.1 only, with a small generated music
# tree (make-media.sh) mounted read-write at /music (the check adds an album
# to it).  The server's scheduled scan and its watcher are off, so only a
# request makes it look.  Creates the first administrator through the
# server's own first-run call and waits for the first scan.  Then writes
# STATEFILE, a shell fragment that sets:
#
#   AXIS_TEST_NAVIDROME_NAME      container name (axis-navidrome-test-...)
#   AXIS_TEST_NAVIDROME_NETWORK   network name
#   AXIS_TEST_NAVIDROME_MEDIA     host directory holding music/
#   AXIS_TEST_NAVIDROME_URL       http://127.0.0.1:PORT
#   AXIS_TEST_NAVIDROME_USER      an administrator's name and password
#   AXIS_TEST_NAVIDROME_PASSWORD
#   AXIS_TEST_NAVIDROME_RUNTIME   podman or docker
#
# Everything it creates carries the axis-navidrome-test- prefix.  Remove it
# with `sh tests/navidrome/down.sh STATEFILE`.
#
# The server has no route to the internet by design: nothing is fetched and
# no metadata service is asked.
#
#   AXIS_TEST_NAVIDROME_IMAGE   override the image
#
# NOT YET PINNED.  The default below is a placeholder: this script was
# written without pulling an image.  Before the first run, pull a release,
# read its digest with
# `podman image inspect --format '{{.Digest}}' docker.io/deluan/navidrome:TAG`
# and put tag and digest in the line below (or set AXIS_TEST_NAVIDROME_IMAGE).
# The script refuses to start while the placeholder is there.

set -u

image=${AXIS_TEST_NAVIDROME_IMAGE:-docker.io/deluan/navidrome:PIN-A-TAG@sha256:PIN-A-DIGEST}

if [ $# -ne 1 ]; then
	echo "usage: $0 STATEFILE" >&2
	exit 2
fi
state=$1
here=$(dirname "$0")

case $image in
*PIN-A-*)
	echo "navidrome: the image is not pinned yet: see the end of the header of $0" >&2
	exit 1
	;;
esac

if command -v podman >/dev/null 2>&1; then
	runtime=podman
elif command -v docker >/dev/null 2>&1; then
	runtime=docker
else
	echo "navidrome: neither podman nor docker is installed" >&2
	exit 1
fi
for tool in curl jq ffmpeg; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "navidrome: $tool is needed" >&2
		exit 1
	fi
done

suffix=$$-$(od -An -N4 -tx4 /dev/urandom | tr -d ' ')
name=axis-navidrome-test-$suffix
network=axis-navidrome-test-net-$suffix
password=$(od -An -N12 -tx1 /dev/urandom | tr -d ' \n')
media=
made_network=0
made_container=0

cleanup_failed() {
	if [ "$made_container" = 1 ]; then
		$runtime rm -f "$name" >/dev/null 2>&1
	fi
	if [ "$made_network" = 1 ]; then
		$runtime network rm "$network" >/dev/null 2>&1
	fi
	case $media in
	*/axis-navidrome-test-media.*) rm -rf -- "$media" ;;
	esac
}
fail() {
	echo "navidrome: $*" >&2
	cleanup_failed
	exit 1
}
trap 'cleanup_failed; exit 129' HUP
trap 'cleanup_failed; exit 130' INT
trap 'cleanup_failed; exit 143' TERM

media=$(mktemp -d "${TMPDIR:-/tmp}/axis-navidrome-test-media.XXXXXX") ||
	fail "cannot make a directory for the music"
sh "$here/make-media.sh" "$media" || fail "cannot generate the music tree"

$runtime network create --internal "$network" >/dev/null ||
	fail "cannot create the network"
made_network=1

extra=
if [ "$runtime" = podman ]; then
	extra="--timeout=7200"
fi
made_container=1
# shellcheck disable=SC2086
$runtime run --detach --rm $extra --name "$name" \
	--label axis-test=1 \
	--network "$network" \
	--publish 127.0.0.1::4533 \
	--volume "$media/music:/music:rw,Z" \
	--env ND_MUSICFOLDER=/music \
	--env ND_SCANSCHEDULE=0 \
	--env ND_AUTOIMPORTPLAYLISTS=false \
	--env ND_ENABLEEXTERNALSERVICES=false \
	--env ND_LASTFM_ENABLED=false \
	--env ND_SPOTIFY_ID= \
	"$image" >/dev/null || {
	made_container=0
	fail "cannot start $image"
}

port=
i=0
while [ $i -lt 1200 ]; do
	port=$($runtime port "$name" 4533/tcp 2>/dev/null | sed -n 's/.*:\([0-9][0-9]*\)$/\1/p' | head -n 1)
	if [ -n "$port" ] &&
		curl -fsS -m 2 -o /dev/null "http://127.0.0.1:$port/rest/ping?v=1.16.1&c=axis-test&u=x&p=x" 2>/dev/null; then
		break
	fi
	# A wrong credential is still an answer: ping replies 200 with a failed status.
	port=
	if [ "$($runtime inspect -f '{{.State.Running}}' "$name" 2>/dev/null)" != true ]; then
		$runtime logs "$name" >&2 2>&1
		fail "the Navidrome container stopped while starting"
	fi
	sleep 0.1
	i=$((i + 1))
done
[ -n "$port" ] || fail "Navidrome did not answer within 120 s"
url=http://127.0.0.1:$port

# The first administrator, by the server's own first-run call.
curl -fsS -m 30 -X POST -H 'Content-Type: application/json' \
	-d "{\"username\":\"axis-test\",\"password\":\"$password\"}" \
	"$url/auth/createAdmin" >/dev/null || fail "cannot create the first administrator"
token=$(curl -fsS -m 30 -X POST -H 'Content-Type: application/json' \
	-d "{\"username\":\"axis-test\",\"password\":\"$password\"}" \
	"$url/auth/login" | jq -r '.token')
[ -n "$token" ] && [ "$token" != null ] || fail "cannot sign in"

# The first scan: asked for through the Subsonic call this check is about.
salt=$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')
t=$(printf '%s%s' "$password" "$salt" | md5sum | cut -d' ' -f1)
curl -fsS -m 30 "$url/rest/startScan?u=axis-test&t=$t&s=$salt&v=1.16.1&c=axis-test&f=json" >/dev/null ||
	fail "cannot start the first scan"
i=0
found=0
while [ $i -lt 600 ]; do
	salt=$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')
	t=$(printf '%s%s' "$password" "$salt" | md5sum | cut -d' ' -f1)
	n=$(curl -fsS -m 10 "$url/rest/search3?u=axis-test&t=$t&s=$salt&v=1.16.1&c=axis-test&f=json&query=Test" |
		jq '[.["subsonic-response"].searchResult3.song // [] | .[]] | length' 2>/dev/null)
	if [ "${n:-0}" -ge 2 ]; then
		found=1
		break
	fi
	sleep 0.5
	i=$((i + 1))
done
[ "$found" = 1 ] || fail "the first scan did not list the two tracks within 5 minutes"

umask 077
{
	echo "AXIS_TEST_NAVIDROME_NAME='$name'"
	echo "AXIS_TEST_NAVIDROME_NETWORK='$network'"
	echo "AXIS_TEST_NAVIDROME_MEDIA='$media'"
	echo "AXIS_TEST_NAVIDROME_URL='$url'"
	echo "AXIS_TEST_NAVIDROME_USER='axis-test'"
	echo "AXIS_TEST_NAVIDROME_PASSWORD='$password'"
	echo "AXIS_TEST_NAVIDROME_RUNTIME='$runtime'"
} >"$state" || fail "cannot write $state"
trap - HUP INT TERM
