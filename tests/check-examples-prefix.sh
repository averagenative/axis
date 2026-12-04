#!/bin/bash
# check-examples-prefix.sh - check-examples.sh refuses a prefix that could be
# the name of something real, before it lists or removes anything; and the
# host ports it publishes the examples on are picked as they must be
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tests/check-examples-prefix.sh          (or: make check-examples-prefix)
#
# tests/check-examples.sh removes every container, pod, network, volume and
# secret named <prefix>-*, and AXIS_XTEST_PREFIX sets the prefix.  With "axis"
# that would be a real installation's own (axis-portal, axis-proxy, axis-db).
# This runs the script with prefixes it must refuse and expects, for each:
# exit status 2, a sentence that says why, and that no container tool and no
# systemctl was called at all.
#
# Nothing real can be touched, whatever the script under test does: podman,
# docker and systemctl are stand-ins that only write down that they were
# called, and the runtime directory and the home directory are an empty
# scratch directory.  Needs nothing but bash.
#
# Then the ports (tests/examples-ports.sh), without a container: the band
# they are picked from lies outside the kernel's range for outgoing
# connections (for made-up ranges, and for this machine's); a port that a
# socket holds (listening, connected, in TIME-WAIT, or UDP: made-up sockets of
# a small Python program) is never picked; no port is picked twice in a run;
# check-examples.sh picks none in a $(...) subshell, which would forget it;
# and `up -d` against a stand-in Compose front end that answers "address
# already in use" is tried again after `down -v` with new ports, at most
# three times in all, and not at all for any other failure.  The checks of
# held ports need python3 and ss, and say so when they are skipped.

set -u

cd "$(dirname "$0")/.." || exit 1

scratch=$(mktemp -d) || exit 1
trap 'rm -rf "$scratch"' EXIT

mkdir "$scratch/bin" "$scratch/home" "$scratch/run"
for tool in podman docker systemctl; do
	printf '#!/bin/sh\necho "%s $*" >> "%s/called"\nexit 1\n' "$tool" "$scratch" > "$scratch/bin/$tool"
	chmod +x "$scratch/bin/$tool"
done

failed=0
checked=0

# refused PREFIX: the script must refuse it.
refused() {
	local out status

	rm -f "$scratch/called"
	out=$(AXIS_XTEST_PREFIX=$1 PATH="$scratch/bin:$PATH" HOME="$scratch/home" XDG_RUNTIME_DIR="$scratch/run" \
		TMPDIR="$scratch" bash tests/check-examples.sh worker 2>&1)
	status=$?
	checked=$((checked + 1))
	if [ "$status" != 2 ]; then
		echo "  FAIL     the prefix \"$1\" was not refused (exit status $status)" >&2
		failed=$((failed + 1))
	elif [ -e "$scratch/called" ]; then
		echo "  FAIL     with the prefix \"$1\" a tool was called before the refusal: $(head -n 1 "$scratch/called")" >&2
		failed=$((failed + 1))
	elif [[ $out != *"AXIS_XTEST_PREFIX must be axis-xtest, with"*"Nothing was listed and nothing was removed."* ]]; then
		echo "  FAIL     the refusal of \"$1\" does not say why: $out" >&2
		failed=$((failed + 1))
	fi
}

# What a real installation is called, what is not a test's prefix, and what
# would say more than a name.
for prefix in axis axis- axis-portal axis-proxy axis-db systemd-axis pod_axis AXIS-XTEST axis-p4 axis-p4x axis-xtes \
	xaxis-xtest axis-xtest- axis-xtest-two axis-xtest_two "axis-xtest two" 'axis-xtest*' 'axis-xtest/..' \
	axis-xtestabcdefghijklm a '*' '?' ' ' 'axis-xtest
axis'; do
	refused "$prefix"
done

if [ "$failed" != 0 ]; then
	echo "check-examples-prefix: $failed of $checked prefixes were not refused as they must be" >&2
	exit 1
fi
echo "  ok       check-examples.sh refuses $checked prefixes that are not a test's, before it calls any tool"

# ---------------------------------------------------------------------------
# The ports.

port_failed=0

port_ok() {
	echo "  ok       ports: $1"
}

port_fail() {
	echo "  FAIL     ports: $1" >&2
	port_failed=$((port_failed + 1))
}

# What check-examples.sh defines for the ports' functions: say, and the
# Compose front end, here a stand-in.  The stand-in's `up -d` fails with
# "address already in use" for the port of A_PORT in .env while the file
# $scratch/taken holds a number above 0 (and counts it down), or with another
# error while $scratch/broken exists.
say() {
	printf '%s %s\n' "$1" "$2" >> "$scratch/said"
}

compose_in() {
	local dir=$1 n

	shift 2
	echo "$*" >> "$scratch/calls"
	[ "$*" = "up -d" ] || return 0
	if [ -e "$scratch/broken" ]; then
		echo "Error: short-name \"made-up\" did not resolve to an alias"
		return 125
	fi
	n=$(cat "$scratch/taken")
	if [ "$n" -gt 0 ]; then
		echo $((n - 1)) > "$scratch/taken"
		echo "Error: unable to start container \"0123abcd\": rootlessport listen tcp 0.0.0.0:$(env_port "$dir/.env" A_PORT): bind: address already in use"
		return 125
	fi
	return 0
}

# shellcheck source=tests/examples-ports.sh
. tests/examples-ports.sh

# band_for RANGE: the band for a made-up kernel range "LOW HIGH".
band_for() {
	echo "$1" > "$scratch/range"
	port_range_file=$scratch/range
	port_band
	echo "$band_low-$band_high"
}

for want in "32768 60999=20000-32767" "25000 60999=20000-24999" "10000 60999=61000-65535" "1024 65535=20000-32767"; do
	got=$(band_for "${want%%=*}")
	if [ "$got" = "${want#*=}" ]; then
		port_ok "with the kernel's range ${want%%=*}, the ports are picked from $got"
	else
		port_fail "with the kernel's range ${want%%=*}, the ports are picked from ${want#*=}, not $got"
	fi
done

# This machine's range: 200 picks, none in it, none twice.
port_range_file=/proc/sys/net/ipv4/ip_local_port_range
used_ports=
read -r eph_low eph_high < "$port_range_file" 2>/dev/null || { eph_low=32768; eph_high=60999; }
port_band
# (A range that leaves no band outside it has the band as it is.)
outside=0
[ "$band_high" -lt "$eph_low" ] || [ "$band_low" -gt "$eph_high" ] && outside=1
bad=
for i in $(seq 200); do
	if ! free_port p; then
		bad="no free port at pick $i"
		break
	fi
	if [ "$outside" = 1 ] && [ "$p" -ge "$eph_low" ] && [ "$p" -le "$eph_high" ]; then
		bad="$p is in the kernel's range $eph_low-$eph_high"
		break
	fi
done
dups=$(echo "$used_ports" | tr ' ' '\n' | sed '/^$/d' | sort | uniq -d | head -n 1)
if [ -z "$bad" ] && [ -z "$dups" ] && [ "$(echo "$used_ports" | wc -w)" = 200 ]; then
	port_ok "200 picks: none in this machine's range for outgoing connections ($eph_low-$eph_high), none twice"
else
	port_fail "200 picks: ${bad:-$dups was picked twice}"
fi

# No pick in a subshell: one there would not be remembered.
if grep -n '\$(free_port' tests/check-examples.sh >&2; then
	port_fail "check-examples.sh picks a port in a \$(...) subshell (above), which forgets it"
else
	port_ok "check-examples.sh picks every port in its own shell"
fi

# Held ports: made-up sockets on four ports that were free.
if command -v python3 >/dev/null 2>&1 && command -v ss >/dev/null 2>&1; then
	used_ports=
	free_port listening && free_port connected && free_port timewait && free_port udp && free_port spare
	mkfifo "$scratch/hold"
	# The program holds its sockets until the script closes its end of the
	# pipe (or ends).
	python3 -I -c '
import socket, sys, time
listening, connected, timewait, udp = (int(a) for a in sys.argv[1:5])
server = socket.socket()
server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
server.bind(("127.0.0.1", listening))
server.listen(4)
def client(port):
    c = socket.socket()
    c.bind(("127.0.0.1", port))
    c.connect(("127.0.0.1", listening))
    return c, server.accept()[0]
held, peer = client(connected)
# Closed by the client first, then by the server: the client side stays in
# TIME-WAIT for a minute.
c, s = client(timewait)
c.close()
time.sleep(0.2)
s.close()
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
u.bind(("127.0.0.1", udp))
print("ready", flush=True)
sys.stdin.read()
' "$listening" "$connected" "$timewait" "$udp" < "$scratch/hold" > "$scratch/held" 2>&1 &
	holder=$!
	exec 7> "$scratch/hold"
	for i in $(seq 100); do
		grep -q ready "$scratch/held" 2>/dev/null && break
		sleep 0.1
	done
	if ! grep -q ready "$scratch/held"; then
		port_fail "the made-up sockets could not be made: $(head -c 300 "$scratch/held")"
	else
		echo "60000 60999" > "$scratch/range"
		port_range_file=$scratch/range
		for held in "listening:$listening" "connected:$connected" "in TIME-WAIT:$timewait" "UDP:$udp"; do
			port_low=${held##*:}
			port_high=$port_low
			used_ports=
			if free_port p; then
				port_fail "a port a socket holds ($held) was picked"
			else
				port_ok "a port a socket holds ($held) is not picked"
			fi
		done
		port_low=$spare
		port_high=$spare
		used_ports=
		if free_port p && [ "$p" = "$spare" ]; then
			port_ok "a port nothing holds ($spare) is picked"
		else
			port_fail "a port nothing holds ($spare) is picked"
		fi
		if free_port p; then
			port_fail "a port picked before ($spare) was picked again"
		else
			port_ok "a port picked before ($spare) is not picked again"
		fi
	fi
	exec 7>&-
	kill "$holder" 2>/dev/null
	wait "$holder" 2>/dev/null
else
	echo "  skipped  ports: held ports (python3 or ss is not installed)"
fi

# `up -d` against the stand-in: taken once, taken every time, another failure.
port_low=20000
port_high=32767
port_range_file=/proc/sys/net/ipv4/ip_local_port_range
port_tries=3
mkdir "$scratch/example"
# up_case TAKEN [broken]: runs up_picking_ports with the stand-in; sets
# status, before (the ports before) and after.
up_case() {
	rm -f "$scratch/calls" "$scratch/said" "$scratch/broken" "$scratch"/up.log*
	echo "$1" > "$scratch/taken"
	[ "${2:-}" = broken ] && : > "$scratch/broken"
	free_port a && free_port b
	printf 'AXIS_IMAGE=made-up\nA_PORT=%s\nB_PORT=%s\n' "$a" "$b" > "$scratch/example/.env"
	before="$a $b"
	port_retries=0
	up_picking_ports part "$scratch/example" axis-xtest-p "$scratch/up.log" A_PORT B_PORT
	status=$?
	after="$(env_port "$scratch/example/.env" A_PORT) $(env_port "$scratch/example/.env" B_PORT)"
	calls=$(tr '\n' ',' < "$scratch/calls")
}

up_case 1
if [ "$status" = 0 ] && [ "$calls" = "up -d,down -v,up -d," ] && [ "$port_retries" = 1 ] &&
	[ "${after% *}" != "${before% *}" ] && [ "${after#* }" != "${before#* }" ] &&
	[ "$(sed -n 's/^AXIS_IMAGE=//p' "$scratch/example/.env")" = made-up ] &&
	grep -q "address already in use" "$scratch/up.log.try-1" &&
	grep -q "part: up -d, try 1 of 3: a port it publishes was taken after it was picked" "$scratch/said" &&
	grep -q "part: down -v, the ports picked anew (A_PORT=${after% *} B_PORT=${after#* }" "$scratch/said"; then
	port_ok "up -d that finds a port taken: down -v, new ports ($before, then $after), up -d again, said"
else
	port_fail "up -d that finds a port taken once: status $status, calls $calls, retries $port_retries, ports $before then $after, said: $(tr '\n' '|' < "$scratch/said" 2>/dev/null)"
fi

up_case 9
if [ "$status" != 0 ] && [ "$calls" = "up -d,down -v,up -d,down -v,up -d," ] && [ "$port_retries" = 2 ]; then
	port_ok "up -d that finds a port taken every time: tried three times in all, then it fails"
else
	port_fail "up -d that finds a port taken every time: status $status, calls $calls, retries $port_retries"
fi

up_case 0 broken
if [ "$status" != 0 ] && [ "$calls" = "up -d," ] && [ "$port_retries" = 0 ] && [ ! -e "$scratch/said" ]; then
	port_ok "up -d that fails for another reason: not tried again"
else
	port_fail "up -d that fails for another reason: status $status, calls $calls, retries $port_retries"
fi

if [ "$port_failed" != 0 ]; then
	echo "check-examples-prefix: $port_failed checks of the ports failed" >&2
	exit 1
fi
