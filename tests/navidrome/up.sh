#!/bin/sh
# up.sh - start a throwaway Navidrome server for the music tests
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/navidrome/up.sh STATEFILE
#
# Starts a Navidrome container on a podman (else docker) network that has
# no route out, published on 127.0.0.1 only, with a small generated music
# tree (make-media.sh) mounted read-write at /music (the check adds albums
# to it and writes a tag).  Its folder watcher is off (ND_SCANNER_WATCHERWAIT=0,
# which Navidrome confirms in its debug log, and the script checks that line) and
# its scheduled scan is off (Navidrome's default; ND_SCANNER_SCHEDULE is left
# empty), so only a request makes it look.  Creates the first administrator
# through the server's own first-run call, an API key for it, and a user who
# is not an administrator, then waits for the first scan.  Then writes
# STATEFILE (mode 600), a shell fragment that sets:
#
#   AXIS_TEST_NAVIDROME_NAME       container name (axis-navidrome-test-...)
#   AXIS_TEST_NAVIDROME_NETWORK    network name
#   AXIS_TEST_NAVIDROME_MEDIA      host directory holding music/
#   AXIS_TEST_NAVIDROME_URL        http://127.0.0.1:PORT
#   AXIS_TEST_NAVIDROME_USER       an administrator's name and password
#   AXIS_TEST_NAVIDROME_PASSWORD
#   AXIS_TEST_NAVIDROME_API_KEY    an API key of that administrator
#   AXIS_TEST_NAVIDROME_LISTENER   a user who is not an administrator, and
#   AXIS_TEST_NAVIDROME_LISTENER_PASSWORD   its password
#   AXIS_TEST_NAVIDROME_RUNTIME    podman or docker
#
# Everything it creates carries the axis-navidrome-test- prefix.  Remove it
# with `sh tests/navidrome/down.sh STATEFILE`.
#
# The throwaway passwords, the key and the server's session token are made
# here and go only through files of mode 600 and curl's standard input,
# never on a command line (where `ps` shows them).
#
# The server has no route to the internet by design: nothing is fetched and
# no metadata service is asked.
#
#   AXIS_TEST_NAVIDROME_IMAGE   override the image
#
# The image is pinned by tag and digest.  The digest is the one of the
# image index (every architecture), as `podman image inspect --format
# '{{.Digest}}'` prints it; it was pulled and measured on 2026-12-26
# (openspec/changes/add-music-module/design.md, section 10).  Under podman
# the container stops by itself after 2 hours (--timeout), should the
# cleanup be killed before it runs; docker has no such option.

set -u

image=${AXIS_TEST_NAVIDROME_IMAGE:-docker.io/deluan/navidrome:0.66.0@sha256:3df0fca81d2b81d3ccff31ab654dff091f87925aaf88ff1724fc4a6baed2e04f}

if [ $# -ne 1 ]; then
	echo "usage: $0 STATEFILE" >&2
	exit 2
fi
state=$1
here=$(dirname "$0")

if command -v podman >/dev/null 2>&1; then
	runtime=podman
elif command -v docker >/dev/null 2>&1; then
	runtime=docker
else
	echo "navidrome: neither podman nor docker is installed" >&2
	exit 1
fi
for tool in curl jq ffmpeg md5sum; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "navidrome: $tool is needed" >&2
		exit 1
	fi
done

random_hex() {
	od -An -N"$1" -tx1 /dev/urandom | tr -d ' \n'
}
random_alnum() {
	LC_ALL=C tr -dc 'A-Za-z0-9' </dev/urandom | head -c "$1"
}

suffix=$$-$(random_hex 4)
name=axis-navidrome-test-$suffix
network=axis-navidrome-test-net-$suffix
password=$(random_hex 12)
listener_password=$(random_hex 12)
api_key=nds_$(random_alnum 22)
media=
secrets=
made_network=0
made_container=0

remove_secrets() {
	case $secrets in
	*/axis-navidrome-test-secrets.*) rm -rf -- "$secrets" ;;
	esac
}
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
	remove_secrets
	rm -f -- "$state"
}
fail() {
	echo "navidrome: $*" >&2
	cleanup_failed
	exit 1
}
trap 'cleanup_failed; exit 129' HUP
trap 'cleanup_failed; exit 130' INT
trap 'cleanup_failed; exit 143' TERM

umask 077
secrets=$(mktemp -d "${TMPDIR:-/tmp}/axis-navidrome-test-secrets.XXXXXX") ||
	fail "cannot make a private directory"
umask 022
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
	--env ND_SCANNER_WATCHERWAIT=0 \
	--env ND_LOGLEVEL=debug \
	--env ND_AUTOIMPORTPLAYLISTS=false \
	--env ND_ENABLEEXTERNALSERVICES=false \
	--env ND_ENABLEINSIGHTSCOLLECTOR=false \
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
	# A wrong credential is still an answer: ping replies 200 with a failed status.
	if [ -n "$port" ] &&
		curl -fsS -m 2 -o /dev/null "http://127.0.0.1:$port/rest/ping?v=1.16.1&c=axis-test&u=x&p=x" 2>/dev/null; then
		break
	fi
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

# The watcher is off: Navidrome says so in its log, at the debug level only
# (hence ND_LOGLEVEL=debug), once its scanner has started, which may be after
# its first answer.
i=0
watcher=
while [ $i -lt 300 ]; do
	if $runtime logs "$name" 2>&1 | grep -qi 'watcher is disabled'; then
		watcher=off
		break
	fi
	sleep 0.1
	i=$((i + 1))
done
if [ "$watcher" != off ]; then
	$runtime logs "$name" 2>&1 | grep -i 'watcher' >&2
	fail "Navidrome's log does not say within 30 s that its folder watcher is off"
fi

# The first administrator, by the server's own first-run call, then a
# session for the native API.
printf '{"username":"axis-test","password":"%s"}' "$password" |
	curl -fsS -m 30 -X POST -H 'Content-Type: application/json' --data-binary @- \
		"$url/auth/createAdmin" >/dev/null || fail "cannot create the first administrator"
printf '{"username":"axis-test","password":"%s"}' "$password" |
	curl -fsS -m 30 -X POST -H 'Content-Type: application/json' --data-binary @- \
		"$url/auth/login" >"$secrets/login.json" || fail "cannot sign in"
jwt=$(jq -r '.token' "$secrets/login.json")
[ -n "$jwt" ] && [ "$jwt" != null ] || fail "cannot sign in"
printf 'x-nd-authorization: Bearer %s\n' "$jwt" >"$secrets/header"

# An API key of the administrator: a player of its own, with the key.
printf '{"name":"axis-test-key","client":"axis-test","apiKey":"%s"}' "$api_key" |
	curl -fsS -m 30 -X POST -H 'Content-Type: application/json' -H @"$secrets/header" --data-binary @- \
		"$url/api/player/" >/dev/null || fail "cannot make an API key"

# A user who is not an administrator.
printf '{"userName":"axis-test-listener","name":"Listener","password":"%s","isAdmin":false}' "$listener_password" |
	curl -fsS -m 30 -X POST -H 'Content-Type: application/json' -H @"$secrets/header" --data-binary @- \
		"$url/api/user" >/dev/null || fail "cannot make a user who is not an administrator"

# A form signed in as the administrator, with the token of Subsonic, on
# standard input.
form_of() {
	salt=$(random_hex 8)
	t=$(printf '%s%s' "$password" "$salt" | md5sum | cut -d' ' -f1)
	printf 'u=axis-test&t=%s&s=%s&v=1.16.1&c=axis-test&f=json%s' "$t" "$salt" "$1"
}

# The first scan, of the whole library.  (Navidrome may be running one of its
# own already: then this one is dropped, and its own lists the tracks.)
form_of '&fullScan=true' |
	curl -fsS -m 30 -X POST -H 'Content-Type: application/x-www-form-urlencoded' --data-binary @- \
		"$url/rest/startScan" >/dev/null || fail "cannot start the first scan"
i=0
found=0
while [ $i -lt 600 ]; do
	n=$(form_of '&query=Test' |
		curl -fsS -m 10 -X POST -H 'Content-Type: application/x-www-form-urlencoded' --data-binary @- \
			"$url/rest/search3" |
		jq '[.["subsonic-response"].searchResult3.song // [] | .[]] | length' 2>/dev/null)
	if [ "${n:-0}" -ge 2 ]; then
		found=1
		break
	fi
	sleep 0.5
	i=$((i + 1))
done
[ "$found" = 1 ] || fail "the first scan did not list the two tracks within 5 minutes"
remove_secrets
secrets=

umask 077
{
	echo "AXIS_TEST_NAVIDROME_NAME='$name'"
	echo "AXIS_TEST_NAVIDROME_NETWORK='$network'"
	echo "AXIS_TEST_NAVIDROME_MEDIA='$media'"
	echo "AXIS_TEST_NAVIDROME_URL='$url'"
	echo "AXIS_TEST_NAVIDROME_USER='axis-test'"
	echo "AXIS_TEST_NAVIDROME_PASSWORD='$password'"
	echo "AXIS_TEST_NAVIDROME_API_KEY='$api_key'"
	echo "AXIS_TEST_NAVIDROME_LISTENER='axis-test-listener'"
	echo "AXIS_TEST_NAVIDROME_LISTENER_PASSWORD='$listener_password'"
	echo "AXIS_TEST_NAVIDROME_RUNTIME='$runtime'"
} >"$state" || fail "cannot write $state"
trap - HUP INT TERM
