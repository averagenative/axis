#!/bin/sh
# up.sh - start a throwaway slskd that cannot reach the Soulseek network
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/slskd/up.sh STATEFILE VERSION MODE
#
# VERSION is 0.26.0 or 0.26.2.  MODE is plain, base-path (slskd under the path
# /made-up) or relay-agent.
#
# THIS SLSKD NEVER REACHES SOULSEEK.  Each of these alone is enough:
#   - its network has no route out (podman's --internal) and no name server;
#     a first container of the same image, which runs a shell and no slskd,
#     proves that on the same network before slskd starts, and the script
#     stops when it does not
#   - it has no Soulseek user name and no password
#   - SLSKD_NO_CONNECT is set
#   - the server's address is set to this container's own loopback
# The running container is asked for the same proof again.
#
# A relay agent answers only once it is connected to its controller, so that
# mode starts a second slskd as the controller, on the same network and kept
# from Soulseek in the same ways.
#
# It is published on 127.0.0.1 only.  Podman alone, rootless: docker is not
# used, since its name server asks the host's.  Everything made here carries
# the axis-slskd-test- prefix; `sh tests/slskd/down.sh STATEFILE` removes it.
# STATEFILE (mode 600) is a shell fragment that sets:
#
#   AXIS_TEST_SLSKD_NAME, AXIS_TEST_SLSKD_NETWORK
#   AXIS_TEST_SLSKD_CONTROLLER  the controller's container, empty without one
#   AXIS_TEST_SLSKD_DIR       the host's directory of downloads/ and app/
#   AXIS_TEST_SLSKD_URL       http://127.0.0.1:PORT
#   AXIS_TEST_SLSKD_KEY       a read-only key, made here
#   AXIS_TEST_SLSKD_VERSION, AXIS_TEST_SLSKD_MODE
#
# The key is in files of mode 600 only, never on a command line.
#
# The images are pinned by tag and by the digest of the image index (every
# architecture), as `podman manifest inspect` confirmed on 2026-12-31.  The
# container stops by itself after 30 minutes, should the cleanup be killed.

set -u

if [ $# -ne 3 ]; then
	echo "usage: $0 STATEFILE VERSION MODE" >&2
	exit 2
fi
state=$1
version=$2
mode=$3
case $version in
0.26.0) digest=sha256:ecd4026d4f8fb504e2cc55323efa2c1f5b56d20d3686b018249cc36b48ea17a6 ;;
0.26.2) digest=sha256:d0963a3e5b16facd295bf4f2156dad0182f246b1b21a032cae12f5494c694843 ;;
*) echo "slskd: no image is pinned for version $version" >&2; exit 2 ;;
esac
case $mode in
plain | base-path | relay-agent) ;;
*) echo "slskd: no mode $mode" >&2; exit 2 ;;
esac
image=docker.io/slskd/slskd:$version@$digest

for tool in podman curl; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "slskd: $tool is needed" >&2
		exit 1
	fi
done
if [ "$(id -u)" = 0 ]; then
	echo "slskd: run this as an ordinary user (rootless podman)" >&2
	exit 1
fi

random_hex() {
	od -An -N"$1" -tx1 /dev/urandom | tr -d ' \n'
}

suffix=$$-$(random_hex 4)
name=axis-slskd-test-$suffix
network=axis-slskd-test-net-$suffix
controller=
relay_key=$(random_hex 20)
relay_secret=$(random_hex 20)
key=$(random_hex 20)
dir=
made_network=0
made_container=0

cleanup_failed() {
	if [ "$made_container" = 1 ]; then
		podman rm -f "$name" >/dev/null 2>&1
	fi
	if [ -n "$controller" ]; then
		podman rm -f "$controller" >/dev/null 2>&1
	fi
	if [ "$made_network" = 1 ]; then
		podman network rm "$network" >/dev/null 2>&1
	fi
	if [ -z "${AXIS_TEST_SLSKD_KEEP:-}" ]; then
		case $dir in
		*/axis-slskd-test-dir.*) rm -rf -- "$dir" ;;
		esac
	fi
	: >"$state"
}
fail() {
	echo "slskd: $*" >&2
	cleanup_failed
	exit 1
}
trap 'cleanup_failed; exit 129' HUP
trap 'cleanup_failed; exit 130' INT
trap 'cleanup_failed; exit 143' TERM

umask 077
dir=$(mktemp -d "${TMPDIR:-/tmp}/axis-slskd-test-dir.XXXXXX") || fail "cannot make a directory"
mkdir "$dir/app" "$dir/downloads" "$dir/controller" "$dir/controller-downloads" || fail "cannot make its directories"

# The configuration that both have: the top, and the web part up to its keys.
config_common() {
	echo "directories:"
	echo "  downloads: /downloads"
	echo "soulseek:"
	echo "  address: 127.0.0.1"
	echo "  port: 1024"
	echo "web:"
	echo "  https:"
	echo "    disabled: true"
	if [ "$mode" = base-path ]; then
		echo "  url_base: /made-up"
	fi
	echo "  authentication:"
	echo "    username: axis-test"
	echo "    password: $(random_hex 16)"
	echo "    api_keys:"
}

podman network create --internal --disable-dns "$network" >/dev/null || fail "cannot create the network"
made_network=1

# The proof: the network is internal, and a container on it has no default
# route, of IPv4 or IPv6, no name server that answers for the outside, and is
# told at once that an address outside (of the range for documentation,
# RFC 5737) cannot be reached.
# shellcheck disable=SC2016
proof='
set -u
bad() { echo "no proof: $*"; exit 1; }
[ -r /proc/net/route ] || bad "the routes cannot be read"
while read -r dev to rest; do
	[ "$to" != 00000000 ] || bad "a default route on $dev"
done </proc/net/route
if [ -r /proc/net/ipv6_route ]; then
	while read -r to bits from fbits via metric refs use flags dev; do
		[ "$to/$bits" != 00000000000000000000000000000000/00 ] || [ "$dev" = lo ] || bad "an IPv6 default route on $dev"
	done </proc/net/ipv6_route
fi
said=$( (exec 3<>/dev/tcp/192.0.2.1/80) 2>&1) && bad "a connection outside was made"
case $said in
*unreachable*) ;;
*) bad "a connection outside failed in another way: $said" ;;
esac
echo "proved: no route out"
'
[ "$(podman network inspect --format '{{.Internal}} {{.DNSEnabled}}' "$network" 2>/dev/null)" = "true false" ] ||
	fail "the network is not one without a route out"
said=$(podman run --rm --network "$network" --dns none --user 65534:65534 --cap-drop all --entrypoint /usr/bin/bash \
	"$image" -c "$proof" 2>&1) || fail "$said"
[ "$said" = "proved: no route out" ] || fail "$said"
echo "slskd $version ($mode): $said, before slskd starts"

# start NAME APPDIR DOWNLOADS [OPTION...]
start() {
	started=$1
	app=$2
	downloads=$3
	shift 3
	podman run --detach --timeout 1800 --name "$started" \
		--label axis-test=1 \
		--network "$network" --dns none "$@" \
		--userns keep-id --user "$(id -u):$(id -g)" \
		--cap-drop all \
		--volume "$app:/app:rw,Z" \
		--volume "$downloads:/downloads:rw,Z" \
		--env SLSKD_NO_CONNECT=true \
		--env SLSKD_NO_VERSION_CHECK=true \
		--env SLSKD_NO_SHARE_SCAN="$no_scan" \
		"$image" >/dev/null || fail "cannot start $image"
	said=$(podman exec "$started" /usr/bin/bash -c "$proof" 2>&1) || fail "$said"
	[ "$said" = "proved: no route out" ] || fail "$said"
}

# (An agent hands its controller the index of what it shares, and is refused
# with none at all: it looks through its shares, of which it has none.)
no_scan=true
address=
if [ "$mode" = relay-agent ]; then
	{
		config_common
		echo "      made_up_relay:"
		echo "        key: $relay_key"
		echo "        role: readwrite"
		echo "relay:"
		echo "  enabled: true"
		echo "  mode: controller"
		echo "  agents:"
		echo "    made_up_agent:"
		echo "      instance_name: made-up-agent"
		echo "      secret: $relay_secret"
	} >"$dir/controller/slskd.yml" || fail "cannot write the controller's configuration"
	controller=axis-slskd-test-controller-$suffix
	start "$controller" "$dir/controller" "$dir/controller-downloads"
	address=$(podman inspect --format '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$controller")
	[ -n "$address" ] || fail "the controller has no address"
fi
{
	config_common
	echo "      axis_test:"
	echo "        key: $key"
	echo "        role: readonly"
	if [ "$mode" = relay-agent ]; then
		echo "instance_name: made-up-agent"
		echo "relay:"
		echo "  enabled: true"
		echo "  mode: agent"
		echo "  controller:"
		echo "    address: http://$address:5030"
		echo "    api_key: $relay_key"
		echo "    secret: $relay_secret"
	fi
} >"$dir/app/slskd.yml" || fail "cannot write its configuration"
[ "$mode" != relay-agent ] || no_scan=false
made_container=1
start "$name" "$dir/app" "$dir/downloads" --publish 127.0.0.1::5030

port=
i=0
while [ $i -lt 200 ]; do
	port=$(podman port "$name" 5030/tcp 2>/dev/null | sed -n 's/^127\.0\.0\.1:\([0-9][0-9]*\)$/\1/p' | head -n 1)
	# (Any answer will do: it asks for a key.)
	if [ -n "$port" ] && curl -sS -m 2 -o /dev/null "http://127.0.0.1:$port/api/v0/session/enabled" 2>/dev/null; then
		break
	fi
	port=
	if [ "$(podman inspect -f '{{.State.Running}}' "$name" 2>/dev/null)" != true ]; then
		podman logs "$name" >&2 2>&1
		fail "the slskd container stopped while starting"
	fi
	sleep 0.2
	i=$((i + 1))
done
if [ -z "$port" ]; then
	[ -z "$controller" ] || podman logs --tail 20 "$controller" >&2 2>&1
	podman logs --tail 20 "$name" >&2 2>&1
	fail "slskd did not answer within a minute"
fi

{
	echo "AXIS_TEST_SLSKD_NAME='$name'"
	echo "AXIS_TEST_SLSKD_NETWORK='$network'"
	echo "AXIS_TEST_SLSKD_CONTROLLER='$controller'"
	echo "AXIS_TEST_SLSKD_DIR='$dir'"
	echo "AXIS_TEST_SLSKD_URL='http://127.0.0.1:$port'"
	echo "AXIS_TEST_SLSKD_KEY='$key'"
	echo "AXIS_TEST_SLSKD_VERSION='$version'"
	echo "AXIS_TEST_SLSKD_MODE='$mode'"
} >"$state" || fail "cannot write $state"
trap - HUP INT TERM
