#!/bin/sh
# measure-owner.sh - read, once, how a real slskd writes its transfers' states
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: sh tests/slskd/measure-owner.sh ADDRESS KEYFILE
#
# Optional, and for a person's own hand only: nothing of Axis runs it
# (add-music-module, design.md section 15, "Measuring the assumptions").
# ADDRESS is your slskd's ("http://127.0.0.1:5030").  KEYFILE is a file that
# holds a read-only API key of it, made for this and removed from slskd
# afterwards, on one line.
#
# It makes exactly two calls, both reads that reach nothing beyond slskd: its
# version, and the list of your downloads.  It prints the version, each
# distinct state with its count, and for the rejected ones how many had each
# known word.  It prints no user name, file, folder, time or id, and words that
# it does not know only as a count.

set -eu
umask 077

if [ $# -ne 2 ]; then
	echo "usage: $0 ADDRESS KEYFILE" >&2
	exit 2
fi
address=${1%/}
for tool in curl jq; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "measure-owner: $tool is needed" >&2
		exit 1
	fi
done

# The key goes to curl through its standard input, never on a command line.
ask() {
	{
		printf 'header = "X-API-Key: '
		tr -d '\r\n' <"$key"
		printf '"\n'
	} | curl -fsS -m 30 --max-redirs 0 --config - "$address$1"
}
key=$2
[ -r "$key" ] || { echo "measure-owner: $key cannot be read" >&2; exit 1; }

printf 'version: '
ask /api/v0/application/version | tr -cd '0-9A-Za-z.+-' | head -c 40
echo
ask /api/v0/transfers/downloads | jq -r '
	def known: ["Banned", "Cancelled", "Complete", "Disallowed extension", "File not shared.", "File read error.",
		"Pending shutdown.", "Too many files", "Too many megabytes", "Queued"];
	[.. | objects | select(has("state") and has("filename"))] as $all
	| "transfers: \($all | length)",
	  "states:",
	  ($all | group_by(.state) | .[] | "  \(.[0].state | tostring | gsub("[^A-Za-z, ]"; "?") | .[0:80]): \(length)"),
	  "words of the rejected:",
	  ($all | map(select(.state | tostring | test("Rejected"))
	      | (.exception // "" | tostring | ltrimstr("Transfer rejected: ")) as $w
	      | if $w == "" then "(none)" elif (known | index($w)) != null then $w else "(other words)" end)
	    | group_by(.) | .[] | "  \(.[0]): \(length)")
'
