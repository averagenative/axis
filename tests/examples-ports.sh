# examples-ports.sh - the host ports tests/check-examples.sh publishes the
# examples on: picked, and picked anew when one is taken before `up -d`
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Sourced by tests/check-examples.sh, and by tests/check-examples-prefix.sh,
# which checks it without a container.  Bash.  The caller defines say (PART
# TEXT) and compose_in (DIR PROJECT ARGS..., the Compose front end with its
# time limit).
#
# A port is picked from a band of ports that the kernel never gives an
# outgoing connection: below its range for them (net.ipv4.ip_local_port_range,
# 32768 to 60999 by default), so 20000 to 32767 by default.  A port in that
# range can be taken at any moment by any connection this machine makes (an
# image pull, the check's own curl, the runner's agent), and a socket that has
# it as its local port, in any state, TIME-WAIT included, makes the listen of
# the published port fail: "rootlessport listen tcp 0.0.0.0:41290: bind:
# address already in use".  A kernel range that leaves no thousand ports below
# PORT_LOW..PORT_HIGH has the band above it; one that leaves neither, the band
# as it is (and `up -d` tries again, below).
#
# A port is free when no TCP socket in any state and no UDP socket on this
# machine has it as its local port (ss), not only when nothing listens on it.
# Every port picked is kept in used_ports until the run ends: no two picks give
# the same port, and no part takes a port that an earlier one still releases.
# free_port sets a variable of the caller's shell; a $(...) around it would be
# a subshell, which forgets the pick.
#
# A port can still be taken between the pick and the start by a program that
# listens on it meanwhile.  up_picking_ports runs `up -d`, and when that
# fails because a published port is in use, takes the example down, picks
# every port of it anew and tries again, at most port_tries times in all,
# saying so each time.

port_low=20000
port_high=32767
# The kernel's range for the local ports of outgoing connections.
port_range_file=/proc/sys/net/ipv4/ip_local_port_range
used_ports=
# How many times `up -d` is tried in all when a published port is taken.
port_tries=${AXIS_XTEST_PORT_TRIES:-3}
# How many times it was tried again, in the whole run.
port_retries=0

# port_band: sets band_low and band_high, the ports picked from.
port_band() {
	local lo=32768 hi=60999

	read -r lo hi < "$port_range_file" 2>/dev/null
	case "$lo$hi" in
	*[!0-9]* | '') lo=32768 hi=60999 ;;
	esac
	if [ "$((lo - 1))" -ge "$((port_low + 999))" ]; then
		band_low=$port_low
		band_high=$((lo - 1 < port_high ? lo - 1 : port_high))
	elif [ "$((65535 - hi))" -ge 1000 ]; then
		band_low=$((hi + 1))
		band_high=65535
	else
		band_low=$port_low
		band_high=$port_high
	fi
}

# port_is_bound PORT: a TCP socket in any state, or a UDP socket, has PORT as
# its local port.
port_is_bound() {
	[ -n "$(ss -Htuan "sport = :$1" 2>/dev/null)" ]
}

# free_port NAME: sets NAME to a free port of the band that this run has not
# picked before.  The walk begins at a random port of the band and tries at
# most 500.  (Its own variables begin with _fp_, so that NAME is the
# caller's.)
free_port() {
	local _fp_span _fp_start _fp_limit _fp_i _fp_p

	port_band
	_fp_span=$((band_high - band_low + 1))
	_fp_limit=$((_fp_span < 500 ? _fp_span : 500))
	_fp_start=$(((RANDOM * 32768 + RANDOM) % _fp_span))
	for ((_fp_i = 0; _fp_i < _fp_limit; _fp_i++)); do
		_fp_p=$((band_low + (_fp_start + _fp_i) % _fp_span))
		case " $used_ports " in
		*" $_fp_p "*) continue ;;
		esac
		port_is_bound "$_fp_p" && continue
		used_ports="$used_ports $_fp_p"
		printf -v "$1" '%s' "$_fp_p"
		return 0
	done
	return 1
}

# env_port FILE NAME: the port of the line NAME=PORT in FILE.
env_port() {
	sed -n "s/^$2=//p" "$1" | tail -n 1
}

# repick_ports FILE NAME...: each line NAME=PORT of FILE gets a port picked
# anew.
repick_ports() {
	local file=$1 name p

	shift
	for name in "$@"; do
		free_port p || return 1
		sed "s/^$name=.*\$/$name=$p/" "$file" > "$file.new" && mv "$file.new" "$file" || return 1
	done
}

# up_picking_ports PART DIR PROJECT LOG NAME...: `up -d` of the example in
# DIR, whose published ports are the lines NAME=PORT of DIR/.env.  On a
# failure because a port is in use: `down -v`, the ports picked anew, and
# `up -d` again, at most port_tries times in all.  The output of the last try
# is in LOG, of an earlier one in LOG.try-N.  The caller reads the ports
# from .env again afterwards.
up_picking_ports() {
	local part=$1 dir=$2 proj=$3 log=$4 try=1 taken

	shift 4
	while :; do
		compose_in "$dir" "$proj" up -d > "$log" 2>&1 && return 0
		taken=$(grep -Ei -m 1 'address already in use|port is already allocated' "$log" | cut -c 1-200)
		[ -n "$taken" ] && [ "$try" -lt "$port_tries" ] || return 1
		say info "$part: up -d, try $try of $port_tries: a port it publishes was taken after it was picked ($taken)"
		mv "$log" "$log.try-$try"
		compose_in "$dir" "$proj" down -v > "$log.down-$try" 2>&1
		if ! repick_ports "$dir/.env" "$@"; then
			say info "$part: no free port to try again with"
			return 1
		fi
		port_retries=$((port_retries + 1))
		try=$((try + 1))
		say info "$part: down -v, the ports picked anew ($(grep -E "^($(IFS='|'; echo "$*"))=" "$dir/.env" | paste -sd ' ' -)), up -d try $try of $port_tries"
	done
}
